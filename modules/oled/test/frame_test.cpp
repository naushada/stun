// Tests for the font and the frame (src/font.h, src/frame.h): every character has a shape,
// text lands where it should, and the SSD1306 and PNG outputs are what the screen and a
// viewer expect.
#include <cstdio>
#include <set>
#include <string>

#include "font.h"
#include "frame.h"

using namespace oled;

namespace {
int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

std::size_t lit(const Frame& f) {
    std::size_t n = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) n += f.pixel(x, y);
    return n;
}
}  // namespace

int main() {
    // The font: a space is empty, every other printable character has a shape of its own
    // (a missing line in the table would show up as an empty or repeated glyph).
    std::set<std::string> shapes;
    for (char ch = '!'; ch <= '~'; ++ch) {
        const auto& g = glyph(ch);
        std::string key(g.begin(), g.end());
        bool empty = true;
        for (auto b : g) empty = empty && b == 0;
        CHECK(!empty);
        CHECK(shapes.insert(key).second);
        const bool tail = ch == 'g' || ch == 'j' || ch == 'p' || ch == 'q' || ch == 'y';
        for (auto b : g) CHECK(tail || (b & 0x80) == 0);
    }
    CHECK(shapes.size() == 94);
    for (auto b : glyph(' ')) CHECK(b == 0);
    CHECK(glyph('\x01') == glyph('?'));
    CHECK(glyph(static_cast<char>(0xC3)) == glyph('?'));

    // 'A' as the font draws it, column by column: a roof with a bar.
    Frame f;
    CHECK(f.blank());
    CHECK(f.text(0, 0, "A") == 6);
    CHECK(f.pixel(2, 0) && f.pixel(1, 1) && !f.pixel(0, 1) && f.pixel(0, 6) && f.pixel(4, 6));
    CHECK(f.pixel(0, 4) && f.pixel(1, 4) && f.pixel(2, 4) && f.pixel(3, 4) && f.pixel(4, 4));  // the bar
    CHECK(!f.pixel(5, 4) && !f.pixel(0, 7));  // the blank column and row

    // Scale: every pixel becomes a square, the cell grows.
    Frame g;
    CHECK(g.text(10, 8, "A", 2) == 12);
    CHECK(g.pixel(14, 8) && g.pixel(15, 9) && !g.pixel(10, 8));
    CHECK(lit(g) == lit(f) * 4);

    // Inverted: a lit cell with the letter cut out of it.
    Frame inv;
    inv.text(0, 0, "A", 1, true);
    CHECK(inv.pixel(0, 0) && !inv.pixel(2, 0) && inv.pixel(5, 3));

    // Text is cut at the edge, never wrapped or drawn past it.
    Frame wide;
    const int used = wide.text(0, 0, std::string(40, 'W'));
    CHECK(used == 21 * 6);
    CHECK(columns(1) == 21 && columns(2) == 10);
    Frame edge;
    edge.text(122, 0, "W");  // five columns fit: 122 to 126
    CHECK(lit(edge) > 0);
    Frame edge2;
    edge2.text(124, 0, "W");  // 124 to 128 does not
    CHECK(lit(edge2) == 0);
    // Drawing outside the picture does nothing.
    Frame out;
    out.set(-1, 0, true);
    out.set(0, 64, true);
    out.fill(120, 60, 20, 20, true);
    CHECK(lit(out) == 8 * 4);
    CHECK(!out.pixel(-1, 0) && !out.pixel(128, 0));

    // SSD1306: page-major, bit 0 is the top pixel of the page.
    Frame s;
    s.set(0, 0, true);
    s.set(1, 7, true);
    s.set(2, 8, true);
    s.set(127, 63, true);
    const auto mem = s.ssd1306();
    CHECK(mem.size() == 1024);
    CHECK(mem[0] == 0x01 && mem[1] == 0x80 && mem[128 + 2] == 0x01 && mem[7 * 128 + 127] == 0x80);
    std::size_t nonzero = 0;
    for (auto b : mem) nonzero += b != 0;
    CHECK(nonzero == 4);

    // ASCII art: 64 lines of 128.
    const std::string art = s.ascii();
    CHECK(art.size() == 64 * 129);
    CHECK(art[0] == '#' && art[1] == '.' && art.compare(art.size() - 2, 2, "#\n") == 0);

    // PNG: the signature, an IHDR of the right size, an IEND, and a CRC that checks out.
    const auto png = s.png(2);
    CHECK(png.size() > 8 + 25 + 12);
    CHECK(png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
    CHECK(std::string(png.begin() + 12, png.begin() + 16) == "IHDR");
    CHECK(png[18] == 1 && png[19] == 0);   // width 256 = 0x0100
    CHECK(png[23] == 0x80);                // height 128 = 0x80
    CHECK(std::string(png.end() - 8, png.end() - 4) == "IEND");
    CHECK(s.png(1) != s.png(2));
    // CRC of "IEND" is a known constant.
    CHECK(png[png.size() - 4] == 0xAE && png[png.size() - 3] == 0x42 && png[png.size() - 2] == 0x60 && png[png.size() - 1] == 0x82);

    // Equality and blank.
    Frame a, b;
    CHECK(a == b && a.blank());
    a.set(3, 3, true);
    CHECK(a != b && !a.blank());

    std::printf(failures ? "oled frame: %d FAILED\n" : "oled frame: all tests passed\n", failures);
    return failures ? 1 : 0;
}
