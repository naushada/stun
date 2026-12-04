// audio_device.h — real audio capture/playback via miniaudio, 16-bit mono
// 8 kHz (the same sample format as the G.711 PCMU payload and the WAV backend).
// miniaudio selects the platform backend (ALSA/PulseAudio on Linux, CoreAudio on
// macOS, WASAPI on Windows).

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace sip::audio {

// Captures 16-bit mono 8 kHz linear PCM from an audio device.
class AudioCapture {
public:
    // Open `device`: "null" is silence and "tone" a 440 Hz sine, both without
    // hardware; any other value uses the platform default device.
    explicit AudioCapture(const std::string& device = "default");
    ~AudioCapture();
    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    bool valid() const;

    // Read up to `frames` samples; returns frames read (0 on error/timeout).
    std::size_t read(int16_t* out, std::size_t frames);

    // Non-blocking single-shot read: returns frames read, 0 if none available.
    std::size_t try_read(int16_t* out, std::size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Plays 16-bit mono 8 kHz linear PCM to an audio device.
class AudioPlayback {
public:
    // "null" discards; "wav:<path>" also saves what is written to that file when
    // the object is destroyed; any other value uses the platform default device.
    explicit AudioPlayback(const std::string& device = "default");
    ~AudioPlayback();
    AudioPlayback(const AudioPlayback&) = delete;
    AudioPlayback& operator=(const AudioPlayback&) = delete;

    bool valid() const;

    // Write `frames` samples; returns frames written (0 on error/timeout).
    std::size_t write(const int16_t* in, std::size_t frames);

    // Non-blocking single-shot write: returns frames written, 0 if full.
    std::size_t try_write(const int16_t* in, std::size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sip::audio
