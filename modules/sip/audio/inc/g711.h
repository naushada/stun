// g711.h — G.711 μ-law (PCMU) codec: 16-bit linear PCM <-> 8-bit μ-law.

#pragma once

#include <cstddef>
#include <cstdint>

namespace sip::audio {

// Encode one 16-bit linear sample (host byte order) to a μ-law byte.
uint8_t linear_to_ulaw(int16_t sample);

// Decode one μ-law byte to a 16-bit linear sample.
int16_t ulaw_to_linear(uint8_t ulaw);

// Bulk encode/decode. `samples` is the number of frames (samples).
void linear_to_ulaw(const int16_t* in, uint8_t* out, std::size_t samples);
void ulaw_to_linear(const uint8_t* in, int16_t* out, std::size_t samples);

}  // namespace sip::audio
