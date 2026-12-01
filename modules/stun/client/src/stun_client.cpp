#include "stun_client.h"

#include "event_loop.h"
#include "udp_socket.h"

#include "log.h"

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <chrono>
#include <cstring>
#include <exception>
#include <vector>

namespace stun::client {

namespace {

// Resolve host:port for a UDP socket; returns false (and logs) on failure.
bool resolve_udp(const std::string& host, const std::string& port, addrinfo** out) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    int rc = getaddrinfo(host.c_str(), port.c_str(), &hints, out);
    if (rc != 0) {
        STUN_LOG_ERROR("client", "resolve failed: %s", gai_strerror(rc));
        return false;
    }
    return true;
}

// Open a UDP socket for the first usable address in `res`, recording the peer
// address to send to. Returns an invalid socket on failure.
framework::UdpSocket connect_socket(const addrinfo* res, const sockaddr** out_addr,
                                    socklen_t* out_len) {
    for (const addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        framework::UdpSocket sock(ai->ai_family);
        if (!sock.valid()) continue;
        *out_addr = ai->ai_addr;
        *out_len = ai->ai_addrlen;
        return sock;
    }
    STUN_LOG_ERROR("client", "socket failed");
    return framework::UdpSocket();
}

// Wait up to `timeout` for one datagram on `fd` (which we do not own).
std::optional<std::vector<uint8_t>> await_response(int fd,
                                                   std::chrono::milliseconds timeout) {
    std::vector<uint8_t> buffer(2048);
    sockaddr_storage from{};
    socklen_t from_len = sizeof(from);
    ssize_t n = -1;

    framework::EventLoop loop;
    loop.add_read(fd, [&](int) {
        n = ::recvfrom(fd, buffer.data(), buffer.size(), 0,
                       reinterpret_cast<sockaddr*>(&from), &from_len);
        loop.stop();
    });
    loop.run_for(timeout);
    loop.remove_read(fd);

    if (n < 0) {
        STUN_LOG_ERROR("client", "no response (timeout or network error)");
        return std::nullopt;
    }
    buffer.resize(static_cast<size_t>(n));
    return buffer;
}

// Decode and validate a Binding response against `request`; return the mapped
// address, or std::nullopt on any mismatch.
std::optional<Endpoint> parse_binding_response(const std::vector<uint8_t>& data,
                                               const Message& request) {
    Message response;
    try {
        response = Message::decode(data);
    } catch (const std::exception& e) {
        STUN_LOG_ERROR("client", "decode failed: %s", e.what());
        return std::nullopt;
    }
    if (response.transaction_id != request.transaction_id) {
        STUN_LOG_ERROR("client", "transaction id mismatch");
        return std::nullopt;
    }
    if (response.type != kBindingResponse) {
        STUN_LOG_ERROR("client", "unexpected message type 0x%04x",
                       static_cast<unsigned>(response.type));
        return std::nullopt;
    }
    auto endpoint = mapped_address(response);
    if (!endpoint) STUN_LOG_ERROR("client", "binding response has no mapped address");
    return endpoint;
}

// Send a Binding request from `fd` to `peer_addr`, await and parse the response.
std::optional<Endpoint> query_from_socket(int fd, const sockaddr* peer_addr,
                                          socklen_t peer_len,
                                          std::chrono::milliseconds timeout) {
    Message request = make_binding_request();
    std::vector<uint8_t> packet = request.encode();

    if (::sendto(fd, packet.data(), packet.size(), 0, peer_addr, peer_len) < 0) {
        STUN_LOG_ERROR("client", "send failed");
        return std::nullopt;
    }

    auto data = await_response(fd, timeout);
    if (!data) return std::nullopt;

    return parse_binding_response(*data, request);
}

}  // namespace

Server parse_server(const std::string& arg, const std::string& default_port) {
    if (!arg.empty() && arg.front() == '[') {
        auto close = arg.find(']');
        if (close != std::string::npos) {
            std::string port = default_port;
            if (close + 1 < arg.size() && arg[close + 1] == ':')
                port = arg.substr(close + 2);
            return {arg.substr(1, close - 1), port};
        }
    }
    auto colon = arg.rfind(':');
    if (colon != std::string::npos && arg.find(':') == colon)
        return {arg.substr(0, colon), arg.substr(colon + 1)};
    return {arg, default_port};
}

Message make_binding_request() {
    Message msg;
    msg.type = kBindingRequest;
    msg.transaction_id = random_transaction_id();
    return msg;
}

std::optional<Endpoint> mapped_address(const Message& response) {
    if (const Attribute* attr = response.find(kAttrXorMappedAddress))
        return decode_mapped_address(attr->value, response.transaction_id, true);
    if (const Attribute* attr = response.find(kAttrMappedAddress))
        return decode_mapped_address(attr->value, response.transaction_id, false);
    return std::nullopt;
}

std::optional<Endpoint> query_reflexive_address(const std::string& host,
                                                const std::string& port,
                                                std::chrono::milliseconds timeout) {
    addrinfo* res = nullptr;
    if (!resolve_udp(host, port, &res)) return std::nullopt;

    const sockaddr* peer_addr = nullptr;
    socklen_t peer_len = 0;
    framework::UdpSocket sock = connect_socket(res, &peer_addr, &peer_len);

    // Copy the peer address before freeing the addrinfo list.
    sockaddr_storage peer{};
    socklen_t plen = peer_len;
    if (plen > sizeof(peer)) plen = sizeof(peer);
    std::memcpy(&peer, peer_addr, plen);
    freeaddrinfo(res);

    if (!sock.valid()) return std::nullopt;

    auto endpoint = query_from_socket(sock.fd(), reinterpret_cast<const sockaddr*>(&peer),
                                      plen, timeout);
    if (endpoint) {
        STUN_LOG_NOTICE("client", "mapped address: %s:%u (%s)",
                        endpoint->address.c_str(), static_cast<unsigned>(endpoint->port),
                        family_name(endpoint->family));
    }
    return endpoint;
}

std::optional<Endpoint> query_reflexive_address_from(int socket_fd,
                                                     const std::string& host,
                                                     const std::string& port,
                                                     std::chrono::milliseconds timeout) {
    addrinfo* res = nullptr;
    if (!resolve_udp(host, port, &res)) return std::nullopt;

    // Copy the first resolved peer address before freeing the addrinfo list.
    sockaddr_storage peer{};
    socklen_t plen = res->ai_addrlen;
    if (plen > sizeof(peer)) plen = sizeof(peer);
    std::memcpy(&peer, res->ai_addr, plen);
    freeaddrinfo(res);

    auto endpoint = query_from_socket(socket_fd, reinterpret_cast<const sockaddr*>(&peer),
                                      plen, timeout);
    if (endpoint) {
        STUN_LOG_NOTICE("client", "mapped address: %s:%u (%s)",
                        endpoint->address.c_str(), static_cast<unsigned>(endpoint->port),
                        family_name(endpoint->family));
    }
    return endpoint;
}

}  // namespace stun::client
