// input.h — where button presses come from: GPIO lines on the bonnet, or a FIFO or file
// of letters (for tests): u d s a b for Up, Down, Select, A, B.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "view.h"

namespace oled {

class Input {
public:
    virtual ~Input() = default;
    // A descriptor to poll for "something to read".
    virtual int fd() const = 0;
    // The presses waiting. Does not block.
    virtual std::vector<Button> read() = 0;
};

// Letters from a FIFO (made if it does not exist) or a file. Anything else is ignored.
std::unique_ptr<Input> make_letter_input(const std::string& path, std::string& error);

// Five GPIO lines of a chip, as pulled-up inputs that go low when pressed. `lines` are the
// offsets for Up, Down, Select, A and B. Presses closer than 50 ms on one line are one press.
std::unique_ptr<Input> make_gpio_input(const std::string& chip, const int (&lines)[5], std::string& error);

}  // namespace oled
