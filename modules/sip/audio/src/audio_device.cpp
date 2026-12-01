#include "audio_device.h"

#include "wav.h"  // kSampleRate / kChannels

#include <alsa/asoundlib.h>

#include <memory>

namespace sip::audio {

namespace {

// C-library resource (snd_pcm_t) via std::unique_ptr + custom deleter.
struct PcmDeleter {
    void operator()(snd_pcm_t* p) const {
        if (p) snd_pcm_close(p);
    }
};
using PcmPtr = std::unique_ptr<snd_pcm_t, PcmDeleter>;

// Configure `pcm` for 16-bit little-endian mono 8 kHz interleaved PCM.
int configure(snd_pcm_t* pcm) {
    snd_pcm_hw_params_t* params;
    snd_pcm_hw_params_alloca(&params);
    int err = snd_pcm_hw_params_any(pcm, params);
    if (err < 0) return err;
    err = snd_pcm_hw_params_set_access(pcm, params, SND_PCM_ACCESS_RW_INTERLEAVED);
    if (err < 0) return err;
    err = snd_pcm_hw_params_set_format(pcm, params, SND_PCM_FORMAT_S16_LE);
    if (err < 0) return err;
    err = snd_pcm_hw_params_set_channels(pcm, params, kChannels);
    if (err < 0) return err;
    unsigned rate = static_cast<unsigned>(kSampleRate);
    err = snd_pcm_hw_params_set_rate_near(pcm, params, &rate, 0);
    if (err < 0) return err;
    return snd_pcm_hw_params(pcm, params);
}

// Open and configure a PCM device; returns null on any failure.
PcmPtr open_pcm(const std::string& device, snd_pcm_stream_t stream) {
    snd_pcm_t* raw = nullptr;
    if (snd_pcm_open(&raw, device.c_str(), stream, 0) < 0) return PcmPtr();
    if (configure(raw) < 0) {
        snd_pcm_close(raw);
        return PcmPtr();
    }
    return PcmPtr(raw);
}

}  // namespace

struct AudioCapture::Impl {
    PcmPtr pcm;
};

AudioCapture::AudioCapture(const std::string& device)
    : impl_(std::make_unique<Impl>()) {
    impl_->pcm = open_pcm(device, SND_PCM_STREAM_CAPTURE);
}

AudioCapture::~AudioCapture() = default;

bool AudioCapture::valid() const {
    return impl_->pcm != nullptr;
}

std::size_t AudioCapture::read(int16_t* out, std::size_t frames) {
    if (!impl_->pcm) return 0;
    snd_pcm_sframes_t n = snd_pcm_readi(impl_->pcm.get(), out,
                                        static_cast<snd_pcm_uframes_t>(frames));
    if (n < 0) {
        n = snd_pcm_recover(impl_->pcm.get(), static_cast<int>(n), 1);
        if (n < 0) return 0;
        n = snd_pcm_readi(impl_->pcm.get(), out, static_cast<snd_pcm_uframes_t>(frames));
        if (n < 0) return 0;
    }
    return static_cast<std::size_t>(n);
}

struct AudioPlayback::Impl {
    PcmPtr pcm;
};

AudioPlayback::AudioPlayback(const std::string& device)
    : impl_(std::make_unique<Impl>()) {
    impl_->pcm = open_pcm(device, SND_PCM_STREAM_PLAYBACK);
}

AudioPlayback::~AudioPlayback() = default;

bool AudioPlayback::valid() const {
    return impl_->pcm != nullptr;
}

std::size_t AudioPlayback::write(const int16_t* in, std::size_t frames) {
    if (!impl_->pcm) return 0;
    snd_pcm_sframes_t n = snd_pcm_writei(impl_->pcm.get(), in,
                                         static_cast<snd_pcm_uframes_t>(frames));
    if (n < 0) {
        n = snd_pcm_recover(impl_->pcm.get(), static_cast<int>(n), 1);
        if (n < 0) return 0;
        n = snd_pcm_writei(impl_->pcm.get(), in, static_cast<snd_pcm_uframes_t>(frames));
        if (n < 0) return 0;
    }
    return static_cast<std::size_t>(n);
}

}  // namespace sip::audio
