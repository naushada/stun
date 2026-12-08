#include "output.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#ifdef __linux__
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#endif

namespace oled {
namespace {

class FileOutput : public Output {
public:
    explicit FileOutput(std::string path) : path_(std::move(path)) {}
    bool show(const Frame& frame) override {
        const std::string temp = path_ + ".tmp";
        std::FILE* f = std::fopen(temp.c_str(), "wb");
        if (!f) return false;
        bool ok;
        const bool text = path_.size() >= 4 && path_.compare(path_.size() - 4, 4, ".txt") == 0;
        if (text) {
            const std::string art = frame.ascii();
            ok = std::fwrite(art.data(), 1, art.size(), f) == art.size();
        } else {
            const auto png = frame.png();
            ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
        }
        ok = (std::fclose(f) == 0) && ok;
        return ok && std::rename(temp.c_str(), path_.c_str()) == 0;
    }

private:
    std::string path_;
};

#ifdef __linux__
class I2cOutput : public Output {
public:
    I2cOutput(int fd, bool flip) : fd_(fd), flip_(flip) {}
    ~I2cOutput() override {
        command({0xAE});  // display off
        ::close(fd_);
    }
    bool init() {
        // The usual start-up of a 128x64 SSD1306 with its own charge pump.
        return command({0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14, 0x20, 0x00,
                        static_cast<std::uint8_t>(flip_ ? 0xA0 : 0xA1), static_cast<std::uint8_t>(flip_ ? 0xC0 : 0xC8),
                        0xDA, 0x12, 0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF});
    }
    bool show(const Frame& frame) override {
        if (!command({0x21, 0x00, 0x7F, 0x22, 0x00, 0x07})) return false;  // the whole screen
        const auto data = frame.ssd1306();
        for (std::size_t pos = 0; pos < data.size(); pos += 32) {
            std::vector<std::uint8_t> packet = {0x40};  // data follows
            packet.insert(packet.end(), data.begin() + static_cast<std::ptrdiff_t>(pos),
                          data.begin() + static_cast<std::ptrdiff_t>(pos + 32));
            if (::write(fd_, packet.data(), packet.size()) != static_cast<ssize_t>(packet.size())) return false;
        }
        return true;
    }

private:
    bool command(const std::vector<std::uint8_t>& bytes) {
        std::vector<std::uint8_t> packet = {0x00};  // commands follow
        packet.insert(packet.end(), bytes.begin(), bytes.end());
        return ::write(fd_, packet.data(), packet.size()) == static_cast<ssize_t>(packet.size());
    }
    int fd_;
    bool flip_;
};
#endif

}  // namespace

std::unique_ptr<Output> make_file_output(const std::string& path) { return std::make_unique<FileOutput>(path); }

std::unique_ptr<Output> make_i2c_output(const std::string& device, int address, bool flip, std::string& error) {
#ifdef __linux__
    const int fd = ::open(device.c_str(), O_RDWR);
    if (fd < 0) {
        error = "cannot open " + device;
        return nullptr;
    }
    if (::ioctl(fd, I2C_SLAVE, address) < 0) {
        ::close(fd);
        error = "cannot talk to address " + std::to_string(address) + " on " + device;
        return nullptr;
    }
    auto out = std::make_unique<I2cOutput>(fd, flip);
    if (!out->init()) {
        error = "the screen does not answer (is the bonnet on, and I2C enabled?)";
        return nullptr;
    }
    return out;
#else
    (void)device; (void)address; (void)flip;
    error = "I2C needs Linux";
    return nullptr;
#endif
}

}  // namespace oled
