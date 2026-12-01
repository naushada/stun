// audio_device.h — real audio capture/playback via ALSA, 16-bit mono 8 kHz
// (the same sample format as the G.711 PCMU payload and the WAV backend).

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace sip::audio {

// Captures 16-bit mono 8 kHz linear PCM from an ALSA device.
class AudioCapture {
public:
    // Open `device` (an ALSA PCM name, e.g. "default"; "null" for testing).
    explicit AudioCapture(const std::string& device = "default");
    ~AudioCapture();
    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    bool valid() const;

    // Read up to `frames` samples; returns frames read (0 on error).
    std::size_t read(int16_t* out, std::size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Plays 16-bit mono 8 kHz linear PCM to an ALSA device.
class AudioPlayback {
public:
    explicit AudioPlayback(const std::string& device = "default");
    ~AudioPlayback();
    AudioPlayback(const AudioPlayback&) = delete;
    AudioPlayback& operator=(const AudioPlayback&) = delete;

    bool valid() const;

    // Write `frames` samples; returns frames written (0 on error).
    std::size_t write(const int16_t* in, std::size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sip::audio
