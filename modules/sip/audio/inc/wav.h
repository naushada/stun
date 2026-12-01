// wav.h — minimal 16-bit mono 8 kHz WAV reader/writer, the headless stand-in
// for a microphone (read) and speaker (write). Real audio devices need an
// ALSA/PulseAudio backend layered on the same sample format.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sip::audio {

constexpr int kSampleRate = 8000;
constexpr int kChannels = 1;
constexpr int kBitsPerSample = 16;

// Read all 16-bit mono samples from a WAV file. Returns false on error or if
// the format is not 16-bit mono 8 kHz PCM.
bool read_wav(const std::string& path, std::vector<int16_t>& samples);

// Write 16-bit mono samples as an 8 kHz PCM WAV file. Returns false on error.
bool write_wav(const std::string& path, const std::vector<int16_t>& samples);

}  // namespace sip::audio
