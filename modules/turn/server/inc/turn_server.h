// turn_server.h — TURN relay server: response builders + transport-agnostic relay.

#pragma once

#include "turn.h"

#include "event_loop.h"
#include "stream_framing.h"
#include "tcp.h"
#include "tls.h"
#include "udp_socket.h"

#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace stun::turn::server {

// --- Response builders (pure, testable) ------------------------------------

Message make_error_response(const Message& request, const ErrorCode& err);
Message make_allocate_response(const Message& request, const Endpoint& relayed,
                               const Endpoint& mapped, uint32_t lifetime);
Message make_refresh_response(const Message& request, uint32_t lifetime);
Message make_create_permission_response(const Message& request);
Message make_channel_bind_response(const Message& request, uint16_t channel);
Message make_data_indication(const Endpoint& peer, const std::vector<uint8_t>& data);
Message make_unauthorized_response(const Message& request, const std::string& realm,
                                   const std::string& nonce);
Message make_stale_nonce_response(const Message& request, const std::string& nonce);

// Data indication with a CONNECTION-ATTEMPT attribute (TCP relay, RFC 8656 §14.20).
Message make_connection_attempt_indication(const Endpoint& peer);

// A time-limited nonce store (RFC 8489 §9.2).
class NonceStore {
public:
    // Hard cap so unauthenticated request floods cannot grow the store without
    // bound. When full, expired nonces are pruned and then the oldest entries
    // are evicted (clients simply re-challenge).
    static constexpr std::size_t kMaxNonces = 4096;

    explicit NonceStore(std::chrono::seconds lifetime = std::chrono::seconds(3600));
    std::string issue(std::chrono::steady_clock::time_point now);
    bool validate(const std::string& nonce, std::chrono::steady_clock::time_point now);
    void prune(std::chrono::steady_clock::time_point now);
    std::size_t size() const { return nonces_.size(); }

private:
    std::chrono::seconds lifetime_;
    std::map<std::string, std::chrono::steady_clock::time_point> nonces_;
};

// A client connection: either a UDP endpoint or a TCP stream.
struct ClientConn {
    enum class Kind { Udp, Tcp };
    Kind kind = Kind::Udp;
    Endpoint peer{};                          // client's address (5-tuple key)
    sockaddr_storage udp_addr{};              // UDP: where to send responses
    socklen_t udp_len = 0;
    framework::TcpConnection* tcp_conn = nullptr;  // TCP: where to send responses

    static ClientConn udp(const sockaddr* addr, socklen_t len);
    static ClientConn tcp(framework::TcpConnection* conn, Endpoint peer);
};

// Per-connection TCP client state: the stream plus its framing parser.
struct TcpClient {
    std::unique_ptr<framework::TcpConnection> conn;
    stun::StreamParser parser;
    Endpoint peer;
};

// A TCP relay: the listening socket at the relayed transport address.
struct TcpRelay {
    std::unique_ptr<framework::TcpListener> listener;
    uint16_t relayed_port = 0;
};

// An accepted peer connection on a TCP relay.
struct TcpPeer {
    std::unique_ptr<framework::TcpConnection> conn;
    Endpoint peer;
    std::string client_key;
};

// Server configuration.
struct TurnConfig {
    std::string relay_address = "127.0.0.1";
    uint16_t port = 3478;
    uint16_t tls_port = 5349;  // 0 disables TLS
    std::string realm = "stun";
    std::string username = "user";
    std::string password = "secret";
    std::string tls_cert;  // PEM path (empty = self-signed)
    std::string tls_key;   // PEM path (empty = self-signed)
};

// --- Relay engine -----------------------------------------------------------

class TurnServer {
public:
    explicit TurnServer(TurnConfig config);
    ~TurnServer() = default;
    TurnServer(const TurnServer&) = delete;
    TurnServer& operator=(const TurnServer&) = delete;

    // Run the event loop until an unrecoverable error; returns an exit code.
    int run();

    // Bind, run the loop for at most `timeout` (zero = until stopped), then
    // return. Used by tests and embedders.
    int run_for(std::chrono::milliseconds timeout);

    // The actual bound client-facing UDP port (after run()/run_for() bound it).
    uint16_t bound_port() const { return bound_port_.load(); }

private:
    struct ClientAddr {
        sockaddr_storage addr{};
        socklen_t len = 0;
    };

    std::string relay_address_;
    uint16_t port_;
    uint16_t tls_port_;
    std::string realm_;
    std::string username_;
    std::vector<uint8_t> key_;  // MD5(username:realm:password)
    NonceStore nonces_;
    framework::UdpSocket client_sock_;
    std::unique_ptr<framework::TlsContext> tls_ctx_;

    std::map<std::string, Allocation> allocations_;           // client_key -> allocation
    std::map<std::string, framework::UdpSocket> relay_socks_; // client_key -> UDP relay socket
    std::map<int, std::string> relay_fd_to_client_;           // relay fd -> client_key
    std::map<std::string, ClientConn> client_conns_;          // client_key -> client connection
    std::map<std::string, ClientAddr> peer_addrs_;            // addr_key -> peer sockaddr
    bool authenticated_request_ = false;  // current request passed MESSAGE-INTEGRITY
    std::atomic<uint16_t> bound_port_{0};

    framework::EventLoop loop_;

    // TCP/bufferevent objects: declared after loop_ so they are destroyed (and
    // freed from the event base) before it.
    std::unique_ptr<framework::TcpListener> tcp_listener_;
    std::unique_ptr<framework::TcpListener> tls_listener_;
    std::map<int, std::unique_ptr<TcpClient>> tcp_clients_;  // tcp fd -> client
    std::map<std::string, TcpRelay> tcp_relays_;             // client_key -> TCP relay
    std::map<int, std::unique_ptr<TcpPeer>> tcp_peers_;      // peer fd -> peer state

    std::optional<Message> authenticate(const Message& msg);
    void expire_allocations();
    void remove_allocation(const std::string& client_key);
    void prune_peer_addrs();
    framework::UdpSocket create_relay_socket();

    void handle_client_readable();
    void handle_datagram(const std::vector<uint8_t>& data, const ClientConn& conn);
    void handle_stun(const Message& msg, const ClientConn& conn);
    void handle_channel_data(const std::vector<uint8_t>& data, const ClientConn& conn);
    void handle_allocate(const Message& msg, const ClientConn& conn);
    void handle_refresh(const Message& msg, const ClientConn& conn);
    void handle_create_permission(const Message& msg, const ClientConn& conn);
    void handle_channel_bind(const Message& msg, const ClientConn& conn);
    void handle_send_indication(const Message& msg, const std::string& client_key);
    void handle_peer_data(int relay_fd);

    void accept_client(evutil_socket_t fd, const sockaddr* addr, socklen_t len, SSL_CTX* ssl_ctx);
    void on_tcp_read(framework::TcpConnection& conn, const uint8_t* data, size_t len);
    void on_tcp_event(framework::TcpConnection& conn, short events);
    void on_relay_accept(const std::string& client_key, evutil_socket_t fd,
                         const sockaddr* addr, socklen_t len);
    void on_peer_tcp_read(framework::TcpConnection& conn, const uint8_t* data, size_t len);
    void on_peer_tcp_event(framework::TcpConnection& conn, short events);

    void send_response(const Message& response, const ClientConn& conn);
    void send_channel_data(const ClientConn& conn, const std::vector<uint8_t>& data);
};

}  // namespace stun::turn::server
