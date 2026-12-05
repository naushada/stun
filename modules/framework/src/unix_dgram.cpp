#include "unix_dgram.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstring>
#include <vector>

namespace framework {

namespace {

bool address(const std::string& path, sockaddr_un& out) {
    out = {};
    out.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(out.sun_path)) return false;
    std::memcpy(out.sun_path, path.c_str(), path.size() + 1);
    return true;
}

const sockaddr* generic(const sockaddr_un& a) {
    return reinterpret_cast<const sockaddr*>(&a);
}

}  // namespace

UnixDgram::~UnixDgram() { close(); }

bool UnixDgram::open(const std::string& local, const std::string& remote) {
    close();
    sockaddr_un mine{};
    sockaddr_un peer{};
    if (!address(local, mine) || !address(remote, peer)) return false;
    fd_ = ::socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd_ < 0) return false;
    ::unlink(local.c_str());  // left by an earlier run
    if (::bind(fd_, generic(mine), sizeof(mine)) != 0) {
        close();
        return false;
    }
    local_ = local;
    // The peer may run as another user in our group.
    if (::chmod(local.c_str(), 0770) != 0 || ::connect(fd_, generic(peer), sizeof(peer)) != 0) {
        close();
        return false;
    }
    return true;
}

void UnixDgram::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    if (!local_.empty()) ::unlink(local_.c_str());
    local_.clear();
}

bool UnixDgram::send(std::string_view data) {
    return fd_ >= 0 && ::send(fd_, data.data(), data.size(), 0) ==
                           static_cast<ssize_t>(data.size());
}

std::optional<std::string> UnixDgram::receive(std::chrono::milliseconds wait) {
    if (fd_ < 0) return std::nullopt;
    pollfd p{fd_, POLLIN, 0};
    if (::poll(&p, 1, static_cast<int>(wait.count())) <= 0) return std::nullopt;
    std::vector<char> buffer(65536);
    const ssize_t n = ::recv(fd_, buffer.data(), buffer.size(), 0);
    if (n < 0) return std::nullopt;
    return std::string(buffer.data(), static_cast<std::size_t>(n));
}

}  // namespace framework
