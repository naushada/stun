// tone_check.h — test helpers: how much of a signal is the 440 Hz test tone.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sip::audio::test {

// Fraction (0..1) of the energy in samples[begin, begin + n) that lies at `hz`,
// by the Goertzel algorithm. A pure tone gives about 1, silence 0.
inline double tone_ratio(const std::vector<int16_t>& samples, std::size_t begin,
                         std::size_t n, double hz = 440.0) {
    const double coeff = 2.0 * std::cos(2.0 * 3.14159265358979323846 * hz / 8000.0);
    double s1 = 0, s2 = 0, energy = 0;
    for (std::size_t i = begin; i < begin + n && i < samples.size(); ++i) {
        const double x = samples[i];
        const double s0 = x + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
        energy += x * x;
    }
    if (energy == 0) return 0;
    return 2.0 * (s1 * s1 + s2 * s2 - coeff * s1 * s2) / (static_cast<double>(n) * energy);
}

}  // namespace sip::audio::test
