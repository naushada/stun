// font.h — a 5x7 font for the printable ASCII characters (32 to 126).
#pragma once

#include <array>
#include <cstdint>

namespace oled {

constexpr int kGlyphWidth = 5;
constexpr int kCellWidth = 6;   // a glyph and one blank column
constexpr int kCellHeight = 8;  // seven rows and one blank row

// The columns of a glyph; bit 0 is the top row. Bit 7 (the eighth row) is used by the
// tails of g, j, p, q and y. Any other character is '?'.
const std::array<std::uint8_t, kGlyphWidth>& glyph(char c);

}  // namespace oled
