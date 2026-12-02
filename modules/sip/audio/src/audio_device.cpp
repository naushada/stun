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
#include <cstring>
#include <memory>
#include <thread>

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

// The device callback fires on miniaudio's internal thread; we move samples
// between it and the synchronous read()/write() via a PCM ring buffer.
void capture_callback(ma_device* device, void* output, const void* input,
                      ma_uint32 frameCount) {
    (void)output;
    auto* rb = static_cast<ma_pcm_rb*>(device->pUserData);
    if (!input) return;
    ma_uint32 n = frameCount;
    void* dst = nullptr;
    if (ma_pcm_rb_acquire_write(rb, &n, &dst) == MA_SUCCESS && dst && n > 0) {
        std::memcpy(dst, input, n * kFrameBytes);
        ma_pcm_rb_commit_write(rb, n);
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
    // "null" forces miniaudio's null backend (capture = silence), which needs no
    // hardware; anything else uses the platform default backend.
    const bool null = (device == "null");
    const ma_backend null_backends[] = {ma_backend_null};
    if (ma_context_init(null ? null_backends : nullptr, null ? 1 : 0, nullptr,
                        &impl_->context) != MA_SUCCESS)
        return;
    impl_->context_ok = true;
    install_audio_log(&impl_->context);

    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_s16;
    config.capture.channels = kChannels;
    config.sampleRate = kSampleRate;
    config.dataCallback = capture_callback;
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

    ~Impl() {
        if (started) ma_device_stop(&device);
        if (device_ok) ma_device_uninit(&device);
        if (rb_ok) ma_pcm_rb_uninit(&rb);
        if (context_ok) ma_context_uninit(&context);
    }
};

AudioPlayback::AudioPlayback(const std::string& device) : impl_(std::make_unique<Impl>()) {
    const bool null = (device == "null");
    const ma_backend null_backends[] = {ma_backend_null};
    if (ma_context_init(null ? null_backends : nullptr, null ? 1 : 0, nullptr,
                        &impl_->context) != MA_SUCCESS)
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
}

AudioPlayback::~AudioPlayback() = default;

bool AudioPlayback::valid() const {
    return impl_->started;
}

std::size_t AudioPlayback::try_write(const int16_t* in, std::size_t frames) {
    if (!impl_->started || frames == 0) return 0;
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
