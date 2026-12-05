// wifi_helper.h — joins a Wi-Fi network through wpa_supplicant's control
// socket, driven by a line protocol (softphone/SPEC.md §7c).

#pragma once

#include <chrono>
#include <string>

namespace wifi {

struct Options {
    std::string control;  // wpa_supplicant's socket, e.g. /run/wpa_supplicant/wlan0
    std::string local;    // our socket; its directory must be writable
    std::string saved;    // Lua file for the network that last worked
    std::chrono::milliseconds connect_timeout{20000};
    std::chrono::milliseconds scan_timeout{10000};
};

// Serve commands from in_fd with events on out_fd until QUIT, end of input or
// stop_fd becoming readable. False if wpa_supplicant cannot be reached.
bool run(const Options& options, int in_fd, int out_fd, int stop_fd = -1);

}  // namespace wifi
