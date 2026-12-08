#include "input.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <memory>
#include <utility>

#ifdef __linux__
#include <linux/gpio.h>
#include <sys/ioctl.h>
#endif

namespace oled {
namespace {

class LetterInput : public Input {
public:
    explicit LetterInput(int fd) : fd_(fd) {}
    ~LetterInput() override { ::close(fd_); }
    int fd() const override { return fd_; }
    std::vector<Button> read() override {
        std::vector<Button> out;
        char buf[64];
        const ssize_t n = ::read(fd_, buf, sizeof(buf));
        for (ssize_t i = 0; i < n; ++i) {
            switch (buf[i]) {
                case 'u': out.push_back(Button::Up); break;
                case 'd': out.push_back(Button::Down); break;
                case 's': out.push_back(Button::Select); break;
                case 'a': out.push_back(Button::A); break;
                case 'b': out.push_back(Button::B); break;
                default: break;
            }
        }
        return out;
    }

private:
    int fd_;
};

#ifdef __linux__
class GpioInput : public Input {
public:
    GpioInput(int fd, const int (&lines)[5]) : fd_(fd) {
        for (int i = 0; i < 5; ++i) lines_[i] = lines[i];
    }
    ~GpioInput() override { ::close(fd_); }
    int fd() const override { return fd_; }
    std::vector<Button> read() override {
        std::vector<Button> out;
        gpio_v2_line_event events[16];
        const ssize_t n = ::read(fd_, events, sizeof(events));
        if (n <= 0) return out;
        const auto now = std::chrono::steady_clock::now();
        for (ssize_t i = 0; i < n / static_cast<ssize_t>(sizeof(gpio_v2_line_event)); ++i) {
            if (events[i].id != GPIO_V2_LINE_EVENT_FALLING_EDGE) continue;  // low = pressed
            for (int k = 0; k < 5; ++k) {
                if (static_cast<int>(events[i].offset) != lines_[k]) continue;
                if (now - last_[k] < std::chrono::milliseconds(50)) continue;  // contact bounce
                last_[k] = now;
                out.push_back(static_cast<Button>(k));
            }
        }
        return out;
    }

private:
    int fd_;
    int lines_[5];
    std::chrono::steady_clock::time_point last_[5]{};
};
#endif

}  // namespace

std::unique_ptr<Input> make_letter_input(const std::string& path, std::string& error) {
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0 && ::mkfifo(path.c_str(), 0600) != 0) {
        error = "cannot make " + path;
        return nullptr;
    }
    // O_RDWR on a FIFO: no end-of-file when a writer goes away.
    const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        error = "cannot open " + path;
        return nullptr;
    }
    return std::make_unique<LetterInput>(fd);
}

std::unique_ptr<Input> make_gpio_input(const std::string& chip, const int (&lines)[5], std::string& error) {
#ifdef __linux__
    const int chip_fd = ::open(chip.c_str(), O_RDONLY | O_CLOEXEC);
    if (chip_fd < 0) {
        error = "cannot open " + chip;
        return nullptr;
    }
    gpio_v2_line_request request;
    std::memset(&request, 0, sizeof(request));
    for (int i = 0; i < 5; ++i) request.offsets[i] = static_cast<__u32>(lines[i]);
    request.num_lines = 5;
    std::strncpy(request.consumer, "softphone-oled", sizeof(request.consumer) - 1);
    request.config.flags = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_UP | GPIO_V2_LINE_FLAG_EDGE_FALLING;
    const int rc = ::ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &request);
    ::close(chip_fd);
    if (rc < 0) {
        error = "cannot take the button lines on " + chip + " (in use, or a kernel older than 5.10)";
        return nullptr;
    }
    return std::make_unique<GpioInput>(request.fd, lines);
#else
    (void)chip; (void)lines;
    error = "GPIO needs Linux";
    return nullptr;
#endif
}

}  // namespace oled
