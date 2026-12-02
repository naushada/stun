// udp_socket.h — a RAII UDP socket over the platform socket API, using
// libevent's evutil shims for portability. Non-copyable, movable.

#pragma once

#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>

#include <cstddef>
#include <cstdint>

namespace framework {

class UdpSocket {
public:
    // An invalid, unopened socket.
    UdpSocket() = default;

    // Open an unbound UDP socket of the given address family (e.g. AF_INET).
    explicit UdpSocket(int family);

    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    ~UdpSocket();

    // (Re)open an unbound UDP socket. Returns false on failure.
    bool open(int family);

    // Close the socket, returning to the invalid state.
    void close();

    // Adopt an existing descriptor without taking ownership (it is never
    // closed by this object). Useful when an API hands out a socket it owns.
    static UdpSocket borrow(int fd);

    bool valid() const { return fd_ >= 0; }
    int fd() const { return fd_; }

    // Set the default destination for send_to()/receive_from() (UDP connect).
    bool connect(const sockaddr* addr, socklen_t len);

    // Bind to the wildcard address for the socket's family.
    bool bind(uint16_t port);

    // Bind to a specific socket address.
    bool bind(const sockaddr* addr, socklen_t len);

    // Send a datagram. Returns bytes sent, or -1 on error.
    ssize_t send_to(const sockaddr* to, socklen_t to_len, const void* data, size_t len);

    // Receive a datagram. Returns bytes received, or -1 on error.
    ssize_t receive_from(sockaddr* from, socklen_t* from_len, void* data, size_t len);

    // Query the bound local address (getsockname). Returns false on failure.
    bool local_address(sockaddr* addr, socklen_t* len) const;

private:
    int fd_ = -1;
    int family_ = AF_INET;
    bool owns_ = true;
};

}  // namespace framework
