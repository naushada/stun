#include "udp_socket.h"

#include <event2/util.h>

#include <arpa/inet.h>
#include <netinet/in.h>

namespace framework {

UdpSocket::UdpSocket(int family) {
    open(family);
}

UdpSocket::UdpSocket(UdpSocket&& other) noexcept
    : fd_(other.fd_), family_(other.family_), owns_(other.owns_) {
    other.fd_ = -1;
}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        family_ = other.family_;
        owns_ = other.owns_;
        other.fd_ = -1;
    }
    return *this;
}

UdpSocket::~UdpSocket() {
    close();
}

UdpSocket UdpSocket::borrow(int fd) {
    UdpSocket sock;
    sock.fd_ = fd;
    sock.owns_ = false;
    return sock;
}

bool UdpSocket::open(int family) {
    close();
    family_ = family;
    owns_ = true;
    fd_ = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    return valid();
}

void UdpSocket::close() {
    if (valid()) {
        if (owns_) evutil_closesocket(fd_);
        fd_ = -1;
    }
}

bool UdpSocket::connect(const sockaddr* addr, socklen_t len) {
    if (!valid()) return false;
    return ::connect(fd_, addr, len) == 0;
}

bool UdpSocket::bind(uint16_t port) {
    if (family_ == AF_INET) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(port);
        return bind(reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    }
    sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_port = htons(port);  // sin6_addr stays zero == in6addr_any
    return bind(reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
}

bool UdpSocket::bind(const sockaddr* addr, socklen_t len) {
    if (!valid()) return false;
    return ::bind(fd_, addr, len) == 0;
}

ssize_t UdpSocket::send_to(const sockaddr* to, socklen_t to_len, const void* data, size_t len) {
    if (!valid()) return -1;
    return ::sendto(fd_, data, len, 0, to, to_len);
}

ssize_t UdpSocket::receive_from(sockaddr* from, socklen_t* from_len, void* data, size_t len) {
    if (!valid()) return -1;
    return ::recvfrom(fd_, data, len, 0, from, from_len);
}

bool UdpSocket::local_address(sockaddr* addr, socklen_t* len) const {
    if (!valid()) return false;
    return ::getsockname(fd_, addr, len) == 0;
}

}  // namespace framework
