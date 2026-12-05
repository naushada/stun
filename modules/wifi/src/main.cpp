// wifi-helper: see softphone/SPEC.md §7c.

#include "wifi_helper.h"

#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <string>

namespace {

int stop_pipe[2];

void on_signal(int) {
    const char byte = 0;
    const ssize_t ignored = ::write(stop_pipe[1], &byte, 1);
    static_cast<void>(ignored);
}

}  // namespace

int main(int argc, char** argv) {
    wifi::Options options;
    options.control = "/run/wpa_supplicant/wlan0";
    options.saved = "/var/lib/softphone/wifi.lua";
    std::string local_dir = "/tmp";
    for (int c; (c = ::getopt(argc, argv, "i:f:d:h")) != -1;) {
        if (c == 'i') options.control = optarg;
        else if (c == 'f') options.saved = optarg;
        else if (c == 'd') local_dir = optarg;
        else {
            std::fprintf(stderr, "usage: wifi-helper [-i control-socket] [-f saved.lua] [-d socket-dir]\n");
            return c == 'h' ? 0 : 2;
        }
    }
    options.local = local_dir + "/wifi-helper-" + std::to_string(::getpid());
    if (::pipe(stop_pipe) != 0) return 1;
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);
    return wifi::run(options, STDIN_FILENO, STDOUT_FILENO, stop_pipe[0]) ? 0 : 1;
}
