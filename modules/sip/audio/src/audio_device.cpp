// audio_device.cpp — cross-platform capture/playback via miniaudio.
// miniaudio picks the backend per platform (ALSA/PulseAudio on Linux,
// CoreAudio on macOS, WASAPI on Windows) and dlopen()s it by default, so no
// build-time audio dependency is required.

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "audio_device.h"

#include "log.h"
#include "wav.h"  // kSampleRate / kChannels

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace sip::audio {

namespace {

constexpr std::size_t kBufferFrames = 8000;   // 1 s of 8 kHz mono
constexpr auto kMaxWait = std::chrono::seconds(2);
constexpr int kFrameBytes = kChannels * static_cast<int>(sizeof(int16_t));

// miniaudio logs to its own callback interface; forward those records into the
// shared JSON logger under module "audio".
void ma_log_bridge(void* /*user*/, ma_uint32 level, const char* message) {
    logging::Level mapped = logging::Level::Debug;
    if (level == MA_LOG_LEVEL_INFO) mapped = logging::Level::Info;
    else if (level == MA_LOG_LEVEL_WARNING) mapped = logging::Level::Warning;
    else if (level == MA_LOG_LEVEL_ERROR) mapped = logging::Level::Error;
    if (!logging::enabled(mapped, "audio")) return;
    logging::log(mapped, "audio", "%s", message ? message : "");
}

void install_audio_log(ma_context* context) {
    ma_log_register_callback(ma_context_get_log(context),
                             ma_log_callback_init(ma_log_bridge, nullptr));
}

// "null" and the test devices run on miniaudio's null backend. Anything else
// must reach real hardware, so the null backend is left out: miniaudio would
// otherwise fall back to it and report success while playing silence.
ma_result init_context(bool null, ma_context* context) {
    if (null) {
        const ma_backend backends[] = {ma_backend_null};
        return ma_context_init(backends, 1, nullptr, context);
    }
    ma_backend enabled[MA_BACKEND_COUNT];
    size_t count = 0;
    if (ma_get_enabled_backends(enabled, MA_BACKEND_COUNT, &count) != MA_SUCCESS)
        return MA_ERROR;
    ma_backend real[MA_BACKEND_COUNT];
    ma_uint32 n = 0;
    for (size_t i = 0; i < count; ++i)
        if (enabled[i] != ma_backend_null && enabled[i] != ma_backend_custom)
            real[n++] = enabled[i];
    if (n == 0) return MA_NO_BACKEND;
    return ma_context_init(real, n, nullptr, context);
}

void log_opened(const char* what, const ma_context& context, const char* name) {
    logging::log(logging::Level::Notice, "audio", "%s opened: backend %s, device %s",
                 what, ma_get_backend_name(context.backend), name);
}

// "tone" capture: 440 Hz at a quarter of full scale.
constexpr double kToneHz = 440.0;
constexpr double kToneAmplitude = 8000.0;
constexpr double kTwoPi = 6.28318530717958647692;
// "wav:<path>" playback records up to this much (10 minutes).
constexpr std::size_t kMaxRecorded = 10 * 60 * 8000;
const std::string kWavPrefix = "wav:";

struct CaptureState {
    ma_pcm_rb* rb = nullptr;
    bool tone = false;
    double phase = 0;  // radians; continuous across callbacks
};

// The device callback fires on miniaudio's internal thread; we move samples
// between it and the synchronous read()/write() via a PCM ring buffer.
void capture_callback(ma_device* device, void* output, const void* input,
                      ma_uint32 frameCount) {
    (void)output;
    auto* state = static_cast<CaptureState*>(device->pUserData);
    if (!input && !state->tone) return;
    // The ring may take the period in two pieces when it wraps.
    ma_uint32 done = 0;
    while (done < frameCount) {
        ma_uint32 n = frameCount - done;
        void* dst = nullptr;
        if (ma_pcm_rb_acquire_write(state->rb, &n, &dst) != MA_SUCCESS || !dst || n == 0)
            return;  // full: drop the rest
        if (state->tone) {
            auto* out = static_cast<int16_t*>(dst);
            for (ma_uint32 i = 0; i < n; ++i) {
                out[i] = static_cast<int16_t>(kToneAmplitude * std::sin(state->phase));
                state->phase = std::fmod(state->phase + kTwoPi * kToneHz / kSampleRate,
                                         kTwoPi);
            }
        } else {
            std::memcpy(dst, static_cast<const int16_t*>(input) + done * kChannels,
                        n * kFrameBytes);
        }
        ma_pcm_rb_commit_write(state->rb, n);
        done += n;
    }
}

void playback_callback(ma_device* device, void* output, const void* input,
                       ma_uint32 frameCount) {
    (void)input;
    auto* rb = static_cast<ma_pcm_rb*>(device->pUserData);
    ma_uint32 n = frameCount;
    void* src = nullptr;
    if (ma_pcm_rb_acquire_read(rb, &n, &src) == MA_SUCCESS && src && n > 0) {
        std::memcpy(output, src, n * kFrameBytes);
        ma_pcm_rb_commit_read(rb, n);
    }
    if (n < frameCount)  // underrun: pad the rest with silence
        std::memset(static_cast<ma_uint8*>(output) + n * kFrameBytes, 0,
                    (frameCount - n) * kFrameBytes);
}

}  // namespace

struct AudioCapture::Impl {
    ma_context context{};
    ma_device device{};
    ma_pcm_rb rb{};
    CaptureState state;
    bool context_ok = false;
    bool device_ok = false;
    bool rb_ok = false;
    bool started = false;

    ~Impl() {
        if (started) ma_device_stop(&device);
        if (device_ok) ma_device_uninit(&device);
        if (rb_ok) ma_pcm_rb_uninit(&rb);
        if (context_ok) ma_context_uninit(&context);
    }
};

AudioCapture::AudioCapture(const std::string& device) : impl_(std::make_unique<Impl>()) {
    // "null" (silence) and "tone" run on miniaudio's null backend, which needs
    // no hardware; anything else uses the platform default backend.
    impl_->state.rb = &impl_->rb;
    impl_->state.tone = (device == "tone");
    const bool null = (device == "null" || impl_->state.tone);
    if (init_context(null, &impl_->context) != MA_SUCCESS)
        return;
    impl_->context_ok = true;
    install_audio_log(&impl_->context);

    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_s16;
    config.capture.channels = kChannels;
    config.sampleRate = kSampleRate;
    config.dataCallback = capture_callback;
    config.pUserData = &impl_->state;
    if (ma_device_init(&impl_->context, &config, &impl_->device) != MA_SUCCESS)
        return;
    impl_->device_ok = true;

    if (ma_pcm_rb_init(ma_format_s16, kChannels, kBufferFrames, nullptr, nullptr,
                       &impl_->rb) != MA_SUCCESS)
        return;
    impl_->rb_ok = true;

    if (ma_device_start(&impl_->device) != MA_SUCCESS) return;
    impl_->started = true;
    if (!null) log_opened("microphone", impl_->context, impl_->device.capture.name);
}

AudioCapture::~AudioCapture() = default;

bool AudioCapture::valid() const {
    return impl_->started;
}

std::size_t AudioCapture::try_read(int16_t* out, std::size_t frames) {
    if (!impl_->started || frames == 0) return 0;
    ma_uint32 avail = ma_pcm_rb_available_read(&impl_->rb);
    if (avail == 0) return 0;
    ma_uint32 n = static_cast<ma_uint32>(std::min(frames, std::size_t{avail}));
    void* src = nullptr;
    if (ma_pcm_rb_acquire_read(&impl_->rb, &n, &src) != MA_SUCCESS || src == nullptr || n == 0)
        return 0;
    std::memcpy(out, src, n * kFrameBytes);
    ma_pcm_rb_commit_read(&impl_->rb, n);
    return n;
}

std::size_t AudioCapture::read(int16_t* out, std::size_t frames) {
    if (!impl_->started) return 0;
    const auto deadline = std::chrono::steady_clock::now() + kMaxWait;
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t n = try_read(out + done, frames - done);
        if (n > 0) {
            done += n;
            continue;
        }
        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done;
}

struct AudioPlayback::Impl {
    ma_context context{};
    ma_device device{};
    ma_pcm_rb rb{};
    bool context_ok = false;
    bool device_ok = false;
    bool rb_ok = false;
    bool started = false;
    std::string record_path;  // "wav:<path>": where to save what was played
    std::vector<int16_t> recorded;

    ~Impl() {
        if (started) ma_device_stop(&device);
        if (device_ok) ma_device_uninit(&device);
        if (rb_ok) ma_pcm_rb_uninit(&rb);
        if (context_ok) ma_context_uninit(&context);
        if (!record_path.empty() && !write_wav(record_path, recorded))
            logging::log(logging::Level::Error, "audio", "could not write %s",
                         record_path.c_str());
    }
};

AudioPlayback::AudioPlayback(const std::string& device) : impl_(std::make_unique<Impl>()) {
    if (device.rfind(kWavPrefix, 0) == 0)
        impl_->record_path = device.substr(kWavPrefix.size());
    const bool null = (device == "null" || !impl_->record_path.empty());
    if (init_context(null, &impl_->context) != MA_SUCCESS)
        return;
    impl_->context_ok = true;
    install_audio_log(&impl_->context);

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_s16;
    config.playback.channels = kChannels;
    config.sampleRate = kSampleRate;
    config.dataCallback = playback_callback;
    config.pUserData = &impl_->rb;
    if (ma_device_init(&impl_->context, &config, &impl_->device) != MA_SUCCESS)
        return;
    impl_->device_ok = true;

    if (ma_pcm_rb_init(ma_format_s16, kChannels, kBufferFrames, nullptr, nullptr,
                       &impl_->rb) != MA_SUCCESS)
        return;
    impl_->rb_ok = true;

    if (ma_device_start(&impl_->device) != MA_SUCCESS) return;
    impl_->started = true;
    if (!null) log_opened("speaker", impl_->context, impl_->device.playback.name);
}

AudioPlayback::~AudioPlayback() = default;

bool AudioPlayback::valid() const {
    return impl_->started;
}

std::size_t AudioPlayback::try_write(const int16_t* in, std::size_t frames) {
    if (!impl_->started || frames == 0) return 0;
    // Recorded as offered, so the file holds exactly what the caller played.
    if (!impl_->record_path.empty() && impl_->recorded.size() + frames <= kMaxRecorded)
        impl_->recorded.insert(impl_->recorded.end(), in, in + frames);
    ma_uint32 avail = ma_pcm_rb_available_write(&impl_->rb);
    if (avail == 0) return 0;
    ma_uint32 n = static_cast<ma_uint32>(std::min(frames, std::size_t{avail}));
    void* dst = nullptr;
    if (ma_pcm_rb_acquire_write(&impl_->rb, &n, &dst) != MA_SUCCESS || dst == nullptr || n == 0)
        return 0;
    std::memcpy(dst, in, n * kFrameBytes);
    ma_pcm_rb_commit_write(&impl_->rb, n);
    return n;
}

std::size_t AudioPlayback::write(const int16_t* in, std::size_t frames) {
    if (!impl_->started) return 0;
    const auto deadline = std::chrono::steady_clock::now() + kMaxWait;
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t n = try_write(in + done, frames - done);
        if (n > 0) {
            done += n;
            continue;
        }
        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done;
}

}  // namespace sip::audio
