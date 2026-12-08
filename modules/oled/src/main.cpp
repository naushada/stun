// oled-ui — shows the softphone's state on a 128x64 SSD1306 OLED and takes the buttons of
// the Adafruit OLED bonnet. It is a client of web-bridge on this machine, like the web page:
// the events from /events, the list from /peers and the commands to /command.
// See softphone/WEB-UI.md, task 9, and modules/oled/README.md.
#include <getopt.h>
#include <poll.h>
#include <signal.h>

#include <chrono>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "bridge.h"
#include "input.h"
#include "output.h"
#include "view.h"

namespace {

volatile sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

const char* kUsage =
    "usage: oled-ui [options]\n"
    "  -p <port>      web-bridge's port on this machine (default 8080; WEB_BRIDGE_TOKEN is sent if set)\n"
    "  -i <device>    I2C device of the screen (default /dev/i2c-1)\n"
    "  -a <address>   I2C address of the screen (default 0x3c)\n"
    "  -F             turn the picture upside down\n"
    "  -c <chip>      GPIO chip of the buttons (default /dev/gpiochip0)\n"
    "  -g <u,d,s,a,b> GPIO lines of Up, Down, Select, A, B (default 17,22,4,5,6; check Adafruit's guide)\n"
    "  -f <file>      write each frame to a file (.txt as ASCII art, else PNG) instead of the screen\n"
    "  -k <path>      read buttons as letters u d s a b from a FIFO or file instead of the GPIO lines\n";

bool parse_lines(const char* text, int (&lines)[5]) {
    char* end = nullptr;
    for (int i = 0; i < 5; ++i) {
        const long v = std::strtol(text, &end, 10);
        if (end == text || v < 0 || v > 255) return false;
        lines[i] = static_cast<int>(v);
        text = end;
        if (i < 4) {
            if (*text != ',') return false;
            ++text;
        }
    }
    return *text == '\0';
}

}  // namespace

int main(int argc, char** argv) {
    int port = 8080;
    std::string i2c = "/dev/i2c-1", chip = "/dev/gpiochip0", frame_file, letters;
    int address = 0x3c;
    bool flip = false;
    int lines[5] = {17, 22, 4, 5, 6};

    int c;
    while ((c = getopt(argc, argv, "p:i:a:Fc:g:f:k:h")) != -1) {
        switch (c) {
            case 'p': port = std::atoi(optarg); break;
            case 'i': i2c = optarg; break;
            case 'a': address = static_cast<int>(std::strtol(optarg, nullptr, 0)); break;
            case 'F': flip = true; break;
            case 'c': chip = optarg; break;
            case 'g':
                if (!parse_lines(optarg, lines)) {
                    std::fprintf(stderr, "oled-ui: -g wants five numbers: 17,22,4,5,6\n");
                    return 2;
                }
                break;
            case 'f': frame_file = optarg; break;
            case 'k': letters = optarg; break;
            case 'h': std::fputs(kUsage, stderr); return 0;
            default: std::fputs(kUsage, stderr); return 2;
        }
    }
    if (port < 1 || port > 65535) {
        std::fprintf(stderr, "oled-ui: bad port\n");
        return 2;
    }

    std::string error;
    std::unique_ptr<oled::Output> out =
        frame_file.empty() ? oled::make_i2c_output(i2c, address, flip, error) : oled::make_file_output(frame_file);
    if (!out) {
        std::fprintf(stderr, "oled-ui: %s\n", error.c_str());
        return 1;
    }
    std::unique_ptr<oled::Input> in =
        letters.empty() ? oled::make_gpio_input(chip, lines, error) : oled::make_letter_input(letters, error);
    if (!in) {
        std::fprintf(stderr, "oled-ui: %s\n", error.c_str());
        return 1;
    }

    struct sigaction action {};
    action.sa_handler = on_signal;
    ::sigemptyset(&action.sa_mask);
    ::sigaction(SIGINT, &action, nullptr);
    ::sigaction(SIGTERM, &action, nullptr);
    ::signal(SIGPIPE, SIG_IGN);

    const char* token = std::getenv("WEB_BRIDGE_TOKEN");
    oled::Bridge bridge(port, token ? token : "");
    oled::Model model;
    oled::Frame shown;
    bool first = true;
    auto next_try = oled::Clock::now();

    auto draw = [&] {
        const oled::Frame frame = model.render();
        if (first || frame != shown) {
            if (!out->show(frame)) std::fprintf(stderr, "oled-ui: cannot write the frame\n");
            shown = frame;
            first = false;
        }
    };
    draw();

    while (!g_stop) {
        const auto now = oled::Clock::now();
        if (bridge.stream_fd() < 0 && now >= next_try) {
            if (bridge.open_stream()) {
                model.connected(true);
                model.set_peers(bridge.peers());
                std::fprintf(stderr, "oled-ui: connected to the bridge on port %d\n", port);
            } else {
                next_try = now + std::chrono::seconds(2);
            }
            draw();
        }
        pollfd fds[2] = {{in->fd(), POLLIN, 0}, {bridge.stream_fd(), POLLIN, 0}};
        const int ready = ::poll(fds, bridge.stream_fd() >= 0 ? 2 : 1, 200);
        if (ready < 0) continue;  // a signal: the loop condition looks at g_stop
        if (fds[0].revents & POLLIN) {
            for (oled::Button b : in->read()) {
                for (const std::string& command : model.press(b, oled::Clock::now())) {
                    if (!bridge.command(command)) std::fprintf(stderr, "oled-ui: a command was not accepted\n");
                }
            }
        }
        if (bridge.stream_fd() >= 0 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            bool lost = false;
            const auto got = bridge.read_lines(lost);
            for (const std::string& line : got) {
                model.event(line, oled::Clock::now());
                if (line == "REGISTERED") model.set_peers(bridge.peers());
            }
            if (lost) {
                bridge.close_stream();
                model.connected(false);
                next_try = oled::Clock::now() + std::chrono::seconds(2);
                std::fprintf(stderr, "oled-ui: lost the bridge\n");
            }
        }
        draw();
    }
    out->show(oled::Frame{});  // a dark screen when the service stops
    return 0;
}
