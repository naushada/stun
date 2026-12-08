#include "frame.h"

#include "font.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace oled {
namespace {

std::uint32_t crc32(const std::uint8_t* data, std::size_t n, std::uint32_t crc = 0) {
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::uint8_t>(v >> shift));
}

void chunk(std::vector<std::uint8_t>& out, const char* type, const std::vector<std::uint8_t>& data) {
    put32(out, static_cast<std::uint32_t>(data.size()));
    std::vector<std::uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    put32(out, crc32(body.data(), body.size()));
}

}  // namespace

bool Frame::pixel(int x, int y) const {
    return x >= 0 && x < kWidth && y >= 0 && y < kHeight && bits_[static_cast<std::size_t>(y * kWidth + x)];
}

void Frame::set(int x, int y, bool on) {
    if (x >= 0 && x < kWidth && y >= 0 && y < kHeight) bits_[static_cast<std::size_t>(y * kWidth + x)] = on;
}

void Frame::fill(int x, int y, int w, int h, bool on) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) set(x + i, y + j, on);
}

int Frame::text(int x, int y, std::string_view s, int scale, bool invert) {
    if (scale < 1) scale = 1;
    int pen = x;
    for (char c : s) {
        if (pen + kGlyphWidth * scale > kWidth) break;
        const auto& g = glyph(c);
        if (invert) fill(pen, y, kCellWidth * scale, kCellHeight * scale, true);
        for (int col = 0; col < kGlyphWidth; ++col)
            for (int row = 0; row < 8; ++row)
                if ((g[static_cast<std::size_t>(col)] >> row) & 1)
                    fill(pen + col * scale, y + row * scale, scale, scale, !invert);
        pen += kCellWidth * scale;
    }
    return pen - x;
}

std::array<std::uint8_t, kWidth * kHeight / 8> Frame::ssd1306() const {
    std::array<std::uint8_t, kWidth * kHeight / 8> out{};
    for (int page = 0; page < kHeight / 8; ++page)
        for (int x = 0; x < kWidth; ++x) {
            std::uint8_t byte = 0;
            for (int bit = 0; bit < 8; ++bit)
                if (pixel(x, page * 8 + bit)) byte = static_cast<std::uint8_t>(byte | (1u << bit));
            out[static_cast<std::size_t>(page * kWidth + x)] = byte;
        }
    return out;
}

std::string Frame::ascii() const {
    std::string out;
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) out += pixel(x, y) ? '#' : '.';
        out += '\n';
    }
    return out;
}

bool Frame::blank() const {
    for (bool b : bits_)
        if (b) return false;
    return true;
}

std::vector<std::uint8_t> Frame::png(int zoom) const {
    if (zoom < 1) zoom = 1;
    const int w = kWidth * zoom, h = kHeight * zoom;
    // Raw scanlines: a filter byte 0, then one byte per pixel (lit = white).
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>((w + 1) * h));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (int x = 0; x < w; ++x) raw.push_back(pixel(x / zoom, y / zoom) ? 0xFF : 0x00);
    }
    // zlib with stored (uncompressed) blocks: a few bytes of header, 65535 at most per block.
    std::vector<std::uint8_t> z = {0x78, 0x01};
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (std::size_t pos = 0; pos < raw.size();) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - pos);
        z.push_back(pos + n == raw.size() ? 1 : 0);
        z.push_back(static_cast<std::uint8_t>(n & 0xFF));
        z.push_back(static_cast<std::uint8_t>(n >> 8));
        z.push_back(static_cast<std::uint8_t>(~n & 0xFF));
        z.push_back(static_cast<std::uint8_t>((~n >> 8) & 0xFF));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
    }
    put32(z, (b << 16) | a);

    std::vector<std::uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<std::uint8_t> head;
    put32(head, static_cast<std::uint32_t>(w));
    put32(head, static_cast<std::uint32_t>(h));
    head.insert(head.end(), {8, 0, 0, 0, 0});  // 8 bits, greyscale, deflate, no filter, no interlace
    chunk(out, "IHDR", head);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

}  // namespace oled
