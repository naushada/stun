// output.h — where a frame goes: the SSD1306 on an I2C bus, or a file (for tests and for
// a look at the screen on a computer).
#pragma once

#include <memory>
#include <string>

#include "frame.h"

namespace oled {

class Output {
public:
    virtual ~Output() = default;
    // False if the frame could not be shown.
    virtual bool show(const Frame& frame) = 0;
};

// Writes the frame to `path` as ASCII art (".txt") or a PNG (anything else), in one step
// (a temporary file, then rename), so a reader never sees half a frame.
std::unique_ptr<Output> make_file_output(const std::string& path);

// The SSD1306 at `address` on the I2C device `device` (for example /dev/i2c-1 and 0x3C).
// `flip` turns the picture upside down (the bonnet may be mounted either way).
// Returns null, with `error` set, if the bus cannot be opened.
std::unique_ptr<Output> make_i2c_output(const std::string& device, int address, bool flip, std::string& error);

}  // namespace oled
