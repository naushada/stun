// unix_dgram.h — a connected AF_UNIX datagram socket with its own bound path,
// as used by control interfaces such as wpa_supplicant's. No project types.

#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace framework {

class UnixDgram {
public:
    UnixDgram() = default;
    UnixDgram(const UnixDgram&) = delete;
    UnixDgram& operator=(const UnixDgram&) = delete;
    ~UnixDgram();

    // Bind to `local` (removed again on close) and connect to `remote`. The
    // peer must be able to write to `local` to answer.
    bool open(const std::string& local, const std::string& remote);
    void close();

    int fd() const { return fd_; }  // for poll(); -1 when closed

    bool send(std::string_view data);
    // One datagram (cut at 64 KiB), waiting up to `wait`.
    std::optional<std::string> receive(std::chrono::milliseconds wait);

private:
    int fd_ = -1;
    std::string local_;
};

}  // namespace framework
