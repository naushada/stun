// frame.h — a 128x64 one-bit picture, and the ways to get it out: the SSD1306's
// memory layout, ASCII art and a PNG file (for a look on a computer).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oled {

constexpr int kWidth = 128;
constexpr int kHeight = 64;

class Frame {
public:
    bool pixel(int x, int y) const;
    void set(int x, int y, bool on);
    void fill(int x, int y, int w, int h, bool on);
    // Text in the 5x7 font, `scale` times as large, from (x, y) at the top left.
    // `invert` draws dark letters on a lit box. A character that does not fit on the
    // row is cut off. Returns the width used in pixels.
    int text(int x, int y, std::string_view s, int scale = 1, bool invert = false);

    // SSD1306 memory: 8 pages of 128 bytes; bit 0 of a byte is the top pixel of its page.
    std::array<std::uint8_t, kWidth * kHeight / 8> ssd1306() const;
    // 64 lines of 128 characters, '#' lit and '.' dark, each line ending in '\n'.
    std::string ascii() const;
    // A greyscale PNG, every pixel drawn `zoom` times as wide and as high.
    std::vector<std::uint8_t> png(int zoom = 4) const;

    bool operator==(const Frame& other) const { return bits_ == other.bits_; }
    bool operator!=(const Frame& other) const { return !(*this == other); }
    bool blank() const;

private:
    std::array<bool, kWidth * kHeight> bits_{};
};

// Columns of text at a scale: 21 at scale 1, 10 at scale 2.
constexpr int columns(int scale) { return kWidth / (6 * scale); }

}  // namespace oled
