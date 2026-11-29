// turn_server.h — TURN relay server: response builders + UDP relay engine.

#pragma once

#include "turn.h"

#include "event_loop.h"
#include "udp_socket.h"

#include <netinet/in.h>
#include <sys/socket.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace stun::turn::server {

// --- Response builders (pure, testable) ------------------------------------

// Error response: echoes the request's method and transaction id with
// ErrorResponse class, carrying an ERROR-CODE attribute.
Message make_error_response(const Message& request, const ErrorCode& err);

// Allocate success: XOR-RELAYED-ADDRESS + XOR-MAPPED-ADDRESS + LIFETIME.
Message make_allocate_response(const Message& request, const Endpoint& relayed,
                               const Endpoint& mapped, uint32_t lifetime);

// Refresh success: LIFETIME only.
Message make_refresh_response(const Message& request, uint32_t lifetime);

// CreatePermission success: no attributes.
Message make_create_permission_response(const Message& request);

// ChannelBind success: echoes CHANNEL-NUMBER.
Message make_channel_bind_response(const Message& request, uint16_t channel);

// Data indication to a client: XOR-PEER-ADDRESS + DATA (fresh transaction id).
Message make_data_indication(const Endpoint& peer, const std::vector<uint8_t>& data);

// 401 Unauthorized challenge carrying REALM + NONCE.
Message make_unauthorized_response(const Message& request, const std::string& realm,
                                   const std::string& nonce);

// 438 Stale Nonce carrying a fresh NONCE.
Message make_stale_nonce_response(const Message& request, const std::string& nonce);

// A time-limited nonce store (RFC 8489 §9.2).
class NonceStore {
public:
    explicit NonceStore(std::chrono::seconds lifetime = std::chrono::seconds(3600));

    // Issue a fresh random nonce and remember it.
    std::string issue(std::chrono::steady_clock::time_point now);

    // True if `nonce` was issued and is still valid as of `now`; prunes expired.
    bool validate(const std::string& nonce, std::chrono::steady_clock::time_point now);

    void prune(std::chrono::steady_clock::time_point now);

private:
    std::chrono::seconds lifetime_;
    std::map<std::string, std::chrono::steady_clock::time_point> nonces_;
};

// --- UDP relay engine -------------------------------------------------------

class TurnServer {
public:
    // `relay_address` is the IP advertised in XOR-RELAYED-ADDRESS.
    TurnServer(std::string relay_address, uint16_t port, std::string realm,
               std::string username, std::string password);
    ~TurnServer() = default;
    TurnServer(const TurnServer&) = delete;
    TurnServer& operator=(const TurnServer&) = delete;

    // Run the event loop until an unrecoverable error; returns an exit code.
    int run();

private:
    struct ClientAddr {
        sockaddr_storage addr{};
        socklen_t len = 0;
    };

    std::string relay_address_;
    uint16_t port_;
    std::string realm_;
    std::string username_;
    std::vector<uint8_t> key_;  // MD5(username:realm:password)
    NonceStore nonces_;
    framework::UdpSocket client_sock_;

    std::map<std::string, Allocation> allocations_;           // client_key -> allocation
    std::map<std::string, framework::UdpSocket> relay_socks_; // client_key -> relay socket
    std::map<int, std::string> relay_fd_to_client_;           // relay fd -> client_key
    std::map<std::string, ClientAddr> client_addrs_;          // client_key -> client sockaddr
    std::map<std::string, ClientAddr> peer_addrs_;            // addr_key -> peer sockaddr

    framework::EventLoop loop_;  // declared last so it is destroyed first

    // Returns an error response to send, or std::nullopt if authenticated.
    std::optional<Message> authenticate(const Message& msg);

    void expire_allocations();
    void remove_allocation(const std::string& client_key);
    framework::UdpSocket create_relay_socket();

    void handle_client_readable();
    void handle_datagram(const std::vector<uint8_t>& data, const sockaddr* from,
                         socklen_t from_len);
    void handle_stun(const Message& msg, const sockaddr* from, socklen_t from_len);
    void handle_channel_data(const std::vector<uint8_t>& data, const sockaddr* from,
                             socklen_t from_len);
    void handle_allocate(const Message& msg, const sockaddr* from, socklen_t from_len);
    void handle_refresh(const Message& msg, const sockaddr* from, socklen_t from_len);
    void handle_create_permission(const Message& msg, const sockaddr* from,
                                  socklen_t from_len);
    void handle_channel_bind(const Message& msg, const sockaddr* from, socklen_t from_len);
    void handle_send_indication(const Message& msg, const std::string& client_key);
    void handle_peer_data(int relay_fd);

    void send_to(const sockaddr* to, socklen_t to_len, const std::vector<uint8_t>& data);
    void send_response(const Message& response, const sockaddr* to, socklen_t to_len);
};

}  // namespace stun::turn::server
