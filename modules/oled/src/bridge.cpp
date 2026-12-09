#include "bridge.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace oled {

int Bridge::connect_to() const {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port_));
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    timeval tv{2, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// The Host is "localhost:port": the bridge refuses other names (DNS rebinding).
std::string Bridge::request(const std::string& method, const std::string& path, const std::string& body, int& status) {
    status = 0;
    const int fd = connect_to();
    if (fd < 0) return "";
    std::string req = method + " " + path + " HTTP/1.1\r\nHost: localhost:" + std::to_string(port_) +
                      "\r\nConnection: close\r\n";
    if (!token_.empty()) req += "X-Token: " + token_ + "\r\n";
    if (method == "POST") req += "X-Softphone: 1\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n" + body;
    if (::write(fd, req.data(), req.size()) != static_cast<ssize_t>(req.size())) {
        ::close(fd);
        return "";
    }
    std::string reply;
    char buf[2048];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) break;
        reply.append(buf, static_cast<std::size_t>(n));
        if (reply.size() > (1u << 20)) break;
    }
    ::close(fd);
    if (reply.compare(0, 9, "HTTP/1.1 ") == 0 || reply.compare(0, 9, "HTTP/1.0 ") == 0) status = std::atoi(reply.c_str() + 9);
    const auto split = reply.find("\r\n\r\n");
    return split == std::string::npos ? "" : reply.substr(split + 4);
}

std::string Bridge::peers() {
    int status = 0;
    const std::string body = request("GET", "/peers", "", status);
    return status == 200 ? body : "";
}

bool Bridge::command(const std::string& line) {
    int status = 0;
    // "WIFI <answer>" is an answer of the Wi-Fi screen, not a command for the client.
    if (line.compare(0, 5, "WIFI ") == 0) request("POST", "/wifi", line.substr(5), status);
    else request("POST", "/command", line, status);
    return status >= 200 && status < 300;
}

bool Bridge::open_stream() {
    close_stream();
    fd_ = connect_to();
    if (fd_ < 0) return false;
    std::string req = "GET /events HTTP/1.1\r\nHost: localhost:" + std::to_string(port_) + "\r\n";
    if (!token_.empty()) req += "X-Token: " + token_ + "\r\n";
    req += "Accept: text/event-stream\r\n\r\n";
    if (::write(fd_, req.data(), req.size()) != static_cast<ssize_t>(req.size())) {
        close_stream();
        return false;
    }
    timeval none{0, 0};  // from here on, reads are only done after poll(): no timeout needed
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
    buffer_.clear();
    headers_done_ = false;
    return true;
}

void Bridge::close_stream() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

std::vector<std::string> Bridge::read_lines(bool& lost) {
    std::vector<std::string> lines;
    lost = false;
    char buf[2048];
    const ssize_t n = ::recv(fd_, buf, sizeof(buf), MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
        lost = true;
        return lines;
    }
    if (n > 0) buffer_.append(buf, static_cast<std::size_t>(n));
    if (buffer_.size() > (1u << 20)) {  // a stream that never ends a frame: start again
        lost = true;
        return lines;
    }
    if (!headers_done_) {
        const auto split = buffer_.find("\r\n\r\n");
        if (split == std::string::npos) return lines;
        if (buffer_.compare(0, 5, "HTTP/") != 0 || buffer_.compare(9, 3, "200") != 0) {
            lost = true;
            return lines;
        }
        buffer_.erase(0, split + 4);
        headers_done_ = true;
    }
    // Frames end with a blank line; each "data: " line is one event line.
    // The stream is chunked (HTTP/1.1): a chunk-size line sits before each frame. It is
    // skipped because only lines that start with "data: " are taken.
    std::size_t end;
    while ((end = buffer_.find("\n\n")) != std::string::npos) {
        const std::string frame = buffer_.substr(0, end);
        buffer_.erase(0, end + 2);
        std::size_t pos = 0;
        while (pos < frame.size()) {
            std::size_t nl = frame.find('\n', pos);
            if (nl == std::string::npos) nl = frame.size();
            const std::string l = frame.substr(pos, nl - pos);
            if (l.compare(0, 6, "data: ") == 0) lines.push_back(l.substr(6));
            pos = nl + 1;
        }
    }
    return lines;
}

}  // namespace oled
