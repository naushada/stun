#include "turn_server.h"

#include "crypto.h"
#include "net.h"

#include "log.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace stun::turn::server {

namespace {

using SteadyClock = std::chrono::steady_clock;

}  // namespace

// --- Response builders ------------------------------------------------------

Message make_error_response(const Message& request, const ErrorCode& err) {
    Message response;
    response.type = make_type(method_of(request.type), MessageClass::ErrorResponse);
    response.transaction_id = request.transaction_id;
    response.add_attribute(kAttrErrorCode, encode_error_code(err));
    return response;
}

Message make_allocate_response(const Message& request, const Endpoint& relayed,
                               const Endpoint& mapped, uint32_t lifetime) {
    Message response;
    response.type = make_type(kMethodAllocate, MessageClass::SuccessResponse);
    response.transaction_id = request.transaction_id;
    response.add_attribute(kAttrXorRelayedAddress,
                           encode_xor_mapped_address(relayed, request.transaction_id));
    response.add_attribute(kAttrXorMappedAddress,
                           encode_xor_mapped_address(mapped, request.transaction_id));
    response.add_attribute(kAttrLifetime, encode_lifetime(lifetime));
    return response;
}

Message make_refresh_response(const Message& request, uint32_t lifetime) {
    Message response;
    response.type = make_type(kMethodRefresh, MessageClass::SuccessResponse);
    response.transaction_id = request.transaction_id;
    response.add_attribute(kAttrLifetime, encode_lifetime(lifetime));
    return response;
}

Message make_create_permission_response(const Message& request) {
    Message response;
    response.type = make_type(kMethodCreatePermission, MessageClass::SuccessResponse);
    response.transaction_id = request.transaction_id;
    return response;
}

Message make_channel_bind_response(const Message& request, uint16_t channel) {
    Message response;
    response.type = make_type(kMethodChannelBind, MessageClass::SuccessResponse);
    response.transaction_id = request.transaction_id;
    response.add_attribute(kAttrChannelNumber, encode_channel_number(channel));
    return response;
}

Message make_data_indication(const Endpoint& peer, const std::vector<uint8_t>& data) {
    Message indication;
    indication.type = make_type(kMethodData, MessageClass::Indication);
    indication.transaction_id = random_transaction_id();
    indication.add_attribute(kAttrXorPeerAddress,
                             encode_xor_mapped_address(peer, indication.transaction_id));
    indication.add_attribute(kAttrData, data);
    return indication;
}

Message make_connection_attempt_indication(const Endpoint& peer) {
    Message indication;
    indication.type = make_type(kMethodData, MessageClass::Indication);
    indication.transaction_id = random_transaction_id();
    indication.add_attribute(kAttrXorPeerAddress,
                             encode_xor_mapped_address(peer, indication.transaction_id));
    indication.add_attribute(kAttrConnectionAttempt, {});
    return indication;
}

Message make_unauthorized_response(const Message& request, const std::string& realm,
                                   const std::string& nonce) {
    Message response;
    response.type = make_type(method_of(request.type), MessageClass::ErrorResponse);
    response.transaction_id = request.transaction_id;
    response.add_attribute(kAttrErrorCode, encode_error_code(ErrorCode{401, "Unauthorized"}));
    response.add_attribute(kAttrRealm, std::vector<uint8_t>(realm.begin(), realm.end()));
    response.add_attribute(kAttrNonce, std::vector<uint8_t>(nonce.begin(), nonce.end()));
    return response;
}

Message make_stale_nonce_response(const Message& request, const std::string& nonce) {
    Message response;
    response.type = make_type(method_of(request.type), MessageClass::ErrorResponse);
    response.transaction_id = request.transaction_id;
    response.add_attribute(kAttrErrorCode, encode_error_code(ErrorCode{438, "Stale Nonce"}));
    response.add_attribute(kAttrNonce, std::vector<uint8_t>(nonce.begin(), nonce.end()));
    return response;
}

NonceStore::NonceStore(std::chrono::seconds lifetime) : lifetime_(lifetime) {}

std::string NonceStore::issue(std::chrono::steady_clock::time_point now) {
    if (nonces_.size() >= kMaxNonces) {
        prune(now);
        while (!nonces_.empty() && nonces_.size() >= kMaxNonces)
            nonces_.erase(nonces_.begin());
    }
    std::string nonce = framework::hex_encode(framework::random_bytes(12));
    nonces_[nonce] = now + lifetime_;
    return nonce;
}

bool NonceStore::validate(const std::string& nonce, std::chrono::steady_clock::time_point now) {
    prune(now);
    auto it = nonces_.find(nonce);
    return it != nonces_.end() && it->second > now;
}

void NonceStore::prune(std::chrono::steady_clock::time_point now) {
    for (auto it = nonces_.begin(); it != nonces_.end();) {
        if (it->second <= now)
            it = nonces_.erase(it);
        else
            ++it;
    }
}

// --- ClientConn -------------------------------------------------------------

ClientConn ClientConn::udp(const sockaddr* addr, socklen_t len) {
    ClientConn c;
    c.kind = Kind::Udp;
    c.peer = stun::endpoint_from_sockaddr(addr);
    std::memcpy(&c.udp_addr, addr, len);
    c.udp_len = len;
    return c;
}

ClientConn ClientConn::tcp(framework::TcpConnection* conn, Endpoint peer) {
    ClientConn c;
    c.kind = Kind::Tcp;
    c.peer = std::move(peer);
    c.tcp_conn = conn;
    return c;
}

// --- TurnServer -------------------------------------------------------------

TurnServer::TurnServer(TurnConfig config)
    : relay_address_(std::move(config.relay_address)),
      port_(config.port),
      tls_port_(config.tls_port),
      realm_(std::move(config.realm)),
      username_(std::move(config.username)) {
    key_ = message_integrity_key(username_, realm_, config.password);
    if (tls_port_ != 0)
        tls_ctx_ = std::make_unique<framework::TlsContext>(config.tls_cert, config.tls_key);
}

int TurnServer::run() { return run_for(std::chrono::milliseconds(0)); }

int TurnServer::run_for(std::chrono::milliseconds timeout) {
    if (!client_sock_.open(AF_INET)) {
        TURN_LOG_ERROR("turn", "socket failed");
        return 1;
    }
    if (!client_sock_.bind(port_)) {
        TURN_LOG_ERROR("turn", "bind failed on udp/%u", static_cast<unsigned>(port_));
        return 1;
    }

    sockaddr_in actual{};
    socklen_t actual_len = sizeof(actual);
    if (client_sock_.local_address(reinterpret_cast<sockaddr*>(&actual), &actual_len))
        bound_port_.store(ntohs(actual.sin_port));
    else
        bound_port_.store(port_);

    tcp_listener_ = std::make_unique<framework::TcpListener>(loop_.base(), port_);
    if (tcp_listener_->valid()) {
        tcp_listener_->set_accept_callback([this](evutil_socket_t fd, const sockaddr* addr,
                                                  socklen_t len) {
            accept_client(fd, addr, len, nullptr);
        });
    } else {
        TURN_LOG_WARNING("turn", "tcp listen failed on tcp/%u", static_cast<unsigned>(port_));
    }

    if (tls_ctx_ && tls_ctx_->valid()) {
        tls_listener_ = std::make_unique<framework::TcpListener>(loop_.base(), tls_port_);
        if (tls_listener_->valid()) {
            SSL_CTX* ssl_ctx = tls_ctx_->ctx();
            tls_listener_->set_accept_callback([this, ssl_ctx](evutil_socket_t fd,
                                                               const sockaddr* addr,
                                                               socklen_t len) {
                accept_client(fd, addr, len, ssl_ctx);
            });
        } else {
            TURN_LOG_WARNING("turn", "tls listen failed on tls/%u",
                             static_cast<unsigned>(tls_port_));
        }
    }

    TURN_LOG_NOTICE("turn", "listening on udp+tcp/%u, relay address %s",
                    static_cast<unsigned>(port_), relay_address_.c_str());

    loop_.add_read(client_sock_.fd(), [this](int) { handle_client_readable(); });
    loop_.add_timer(std::chrono::seconds(1), [this] { expire_allocations(); });

    if (timeout.count() > 0)
        loop_.run_for(timeout);
    else
        loop_.run();
    return 0;
}

std::optional<Message> TurnServer::authenticate(const Message& msg) {
    auto now = SteadyClock::now();

    const Attribute* user = msg.find(kAttrUsername);
    const Attribute* mi = msg.find(kAttrMessageIntegrity);
    if (user == nullptr || mi == nullptr)
        return make_unauthorized_response(msg, realm_, nonces_.issue(now));

    const Attribute* nonce_attr = msg.find(kAttrNonce);
    if (nonce_attr == nullptr ||
        !nonces_.validate(std::string(nonce_attr->value.begin(), nonce_attr->value.end()), now))
        return make_stale_nonce_response(msg, nonces_.issue(now));

    std::string username(user->value.begin(), user->value.end());
    if (username != username_ || !verify_message_integrity(msg, key_))
        return make_error_response(msg, ErrorCode{441, "Wrong Credentials"});

    return std::nullopt;
}

void TurnServer::handle_client_readable() {
    std::vector<uint8_t> buffer(65536);
    sockaddr_storage from{};
    socklen_t from_len = sizeof(from);
    ssize_t n = client_sock_.receive_from(reinterpret_cast<sockaddr*>(&from), &from_len,
                                          buffer.data(), buffer.size());
    if (n < 0) {
        TURN_LOG_ERROR("turn", "recvfrom failed");
        return;
    }
    handle_datagram(std::vector<uint8_t>(buffer.begin(), buffer.begin() + n),
                    ClientConn::udp(reinterpret_cast<sockaddr*>(&from), from_len));
}

void TurnServer::expire_allocations() {
    auto now = SteadyClock::now();
    std::vector<std::string> to_remove;
    for (auto& [key, alloc] : allocations_) {
        alloc.prune_expired_permissions(now);
        if (alloc.expired(now)) to_remove.push_back(key);
    }
    for (const auto& key : to_remove) remove_allocation(key);
}

void TurnServer::remove_allocation(const std::string& client_key) {
    auto sit = relay_socks_.find(client_key);
    if (sit != relay_socks_.end()) {
        loop_.remove_read(sit->second.fd());
        relay_fd_to_client_.erase(sit->second.fd());
        relay_socks_.erase(sit);  // UdpSocket destructor closes the fd
    }

    tcp_relays_.erase(client_key);  // closes the relay listener

    for (auto it = tcp_peers_.begin(); it != tcp_peers_.end();) {
        if (it->second->client_key == client_key)
            it = tcp_peers_.erase(it);  // closes the peer connection
        else
            ++it;
    }

    allocations_.erase(client_key);
    client_conns_.erase(client_key);
    prune_peer_addrs();
    TURN_LOG_INFO("turn", "removed allocation for %s", client_key.c_str());
}

// peer_addrs_ is only consulted for channel-bound peers, so drop entries that
// no live allocation's channel bindings reference.
void TurnServer::prune_peer_addrs() {
    for (auto it = peer_addrs_.begin(); it != peer_addrs_.end();) {
        bool referenced = false;
        for (const auto& [key, alloc] : allocations_) {
            for (const auto& [channel, addr] : alloc.channels) {
                if (addr == it->first) {
                    referenced = true;
                    break;
                }
            }
            if (referenced) break;
        }
        if (referenced)
            ++it;
        else
            it = peer_addrs_.erase(it);
    }
}

framework::UdpSocket TurnServer::create_relay_socket() {
    framework::UdpSocket sock(AF_INET);
    if (!sock.valid()) return framework::UdpSocket();
    if (!sock.bind(0)) return framework::UdpSocket();  // destructor closes on failure
    return sock;
}

void TurnServer::handle_datagram(const std::vector<uint8_t>& data, const ClientConn& conn) {
    if (data.empty()) return;
    if (looks_like_channel_data(data[0])) {
        handle_channel_data(data, conn);
        return;
    }

    Message msg;
    try {
        msg = Message::decode(data);
    } catch (const std::exception& e) {
        TURN_LOG_DEBUG("turn", "decode failed: %s", e.what());
        return;
    }
    handle_stun(msg, conn);
}

void TurnServer::handle_stun(const Message& msg, const ClientConn& conn) {
    MessageClass cls = class_of(msg.type);
    uint16_t method = method_of(msg.type);
    authenticated_request_ = false;

    if (cls == MessageClass::Indication) {
        if (method == kMethodSend) handle_send_indication(msg, addr_key(conn.peer));
        return;
    }

    if (cls != MessageClass::Request) return;  // ignore responses and unknown classes

    if (auto challenge = authenticate(msg)) {
        send_response(*challenge, conn);
        return;
    }
    authenticated_request_ = true;

    switch (method) {
    case kMethodAllocate:
        handle_allocate(msg, conn);
        break;
    case kMethodRefresh:
        handle_refresh(msg, conn);
        break;
    case kMethodCreatePermission:
        handle_create_permission(msg, conn);
        break;
    case kMethodChannelBind:
        handle_channel_bind(msg, conn);
        break;
    default:
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
    }
    authenticated_request_ = false;
}

void TurnServer::handle_allocate(const Message& msg, const ClientConn& conn) {
    const Attribute* rt = msg.find(kAttrRequestedTransport);
    if (rt == nullptr) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
        return;
    }
    auto proto = decode_requested_transport(rt->value);
    if (!proto.has_value() || (*proto != kProtoUdp && *proto != kProtoTcp)) {
        send_response(make_error_response(msg, ErrorCode{442, "Unsupported Transport Protocol"}),
                      conn);
        return;
    }

    std::string client_key = addr_key(conn.peer);
    if (allocations_.count(client_key)) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), conn);
        return;
    }

    uint16_t relayed_port = 0;
    Allocation alloc;
    alloc.client_key = client_key;
    alloc.transport = *proto;
    alloc.expires_at = SteadyClock::now() + std::chrono::seconds(kDefaultAllocationLifetime);

    if (*proto == kProtoUdp) {
        framework::UdpSocket relay_sock = create_relay_socket();
        if (!relay_sock.valid()) {
            send_response(make_error_response(msg, ErrorCode{500, "Server Error"}), conn);
            return;
        }

        sockaddr_in bound{};
        socklen_t bound_len = sizeof(bound);
        if (relay_sock.local_address(reinterpret_cast<sockaddr*>(&bound), &bound_len))
            relayed_port = ntohs(bound.sin_port);

        alloc.relayed_port = relayed_port;
        allocations_[client_key] = alloc;
        relay_socks_.emplace(client_key, std::move(relay_sock));
        int relay_fd = relay_socks_.at(client_key).fd();
        relay_fd_to_client_[relay_fd] = client_key;
        loop_.add_read(relay_fd, [this](int fd) { handle_peer_data(fd); });
    } else {
        TcpRelay relay;
        relay.listener = std::make_unique<framework::TcpListener>(loop_.base(), 0);
        if (!relay.listener->valid()) {
            send_response(make_error_response(msg, ErrorCode{500, "Server Error"}), conn);
            return;
        }
        relay.relayed_port = relay.listener->port();
        relayed_port = relay.relayed_port;

        alloc.relayed_port = relayed_port;
        allocations_[client_key] = alloc;
        relay.listener->set_accept_callback(
            [this, client_key](evutil_socket_t fd, const sockaddr* addr, socklen_t len) {
                on_relay_accept(client_key, fd, addr, len);
            });
        tcp_relays_.emplace(client_key, std::move(relay));
    }

    client_conns_[client_key] = conn;

    Endpoint relayed{relay_address_, relayed_port, kFamilyIPv4};
    send_response(make_allocate_response(msg, relayed, conn.peer, kDefaultAllocationLifetime),
                  conn);
    TURN_LOG_INFO("turn", "allocated %s relay %s:%u for %s",
                  (*proto == kProtoTcp) ? "tcp" : "udp", relay_address_.c_str(),
                  static_cast<unsigned>(relayed_port), client_key.c_str());
}

void TurnServer::handle_refresh(const Message& msg, const ClientConn& conn) {
    std::string client_key = addr_key(conn.peer);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), conn);
        return;
    }

    uint32_t lifetime = kDefaultAllocationLifetime;
    const Attribute* lt = msg.find(kAttrLifetime);
    if (lt) {
        auto v = decode_lifetime(lt->value);
        if (v.has_value()) lifetime = std::min(*v, kMaxLifetime);
    }

    if (lifetime == 0) {
        remove_allocation(client_key);
        send_response(make_refresh_response(msg, 0), conn);
        return;
    }

    it->second.expires_at = SteadyClock::now() + std::chrono::seconds(lifetime);
    send_response(make_refresh_response(msg, lifetime), conn);
}

void TurnServer::handle_create_permission(const Message& msg, const ClientConn& conn) {
    std::string client_key = addr_key(conn.peer);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), conn);
        return;
    }

    auto now = SteadyClock::now();
    bool any = false;
    for (const auto& attr : msg.attributes) {
        if (attr.type != kAttrXorPeerAddress) continue;
        try {
            Endpoint peer = decode_mapped_address(attr.value, msg.transaction_id, true);
            it->second.add_permission(peer, now, std::chrono::seconds(kDefaultPermissionLifetime));
            any = true;
        } catch (const std::exception&) {
            // Malformed peer address: skip this attribute.
        }
    }

    if (!any) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
        return;
    }
    send_response(make_create_permission_response(msg), conn);
}

void TurnServer::handle_channel_bind(const Message& msg, const ClientConn& conn) {
    std::string client_key = addr_key(conn.peer);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), conn);
        return;
    }

    const Attribute* cn = msg.find(kAttrChannelNumber);
    const Attribute* xp = msg.find(kAttrXorPeerAddress);
    if (cn == nullptr || xp == nullptr) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
        return;
    }

    auto channel = decode_channel_number(cn->value);
    if (!channel.has_value() || *channel < kChannelMin || *channel > kChannelMax) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
        return;
    }

    Endpoint peer;
    try {
        peer = decode_mapped_address(xp->value, msg.transaction_id, true);
    } catch (const std::exception&) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
        return;
    }

    auto now = SteadyClock::now();
    if (!it->second.bind_channel(*channel, peer, now,
                                 std::chrono::seconds(kDefaultPermissionLifetime))) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), conn);
        return;
    }

    ClientAddr pa;
    if (stun::endpoint_to_sockaddr(peer, pa.addr, pa.len)) peer_addrs_[addr_key(peer)] = pa;

    send_response(make_channel_bind_response(msg, *channel), conn);
}

void TurnServer::handle_send_indication(const Message& msg, const std::string& client_key) {
    auto ait = allocations_.find(client_key);
    if (ait == allocations_.end()) return;

    const Attribute* xp = msg.find(kAttrXorPeerAddress);
    const Attribute* data = msg.find(kAttrData);
    if (xp == nullptr || data == nullptr) return;

    Endpoint peer;
    try {
        peer = decode_mapped_address(xp->value, msg.transaction_id, true);
    } catch (const std::exception&) {
        return;
    }

    auto now = SteadyClock::now();
    if (!ait->second.permitted(peer, now)) return;  // drop

    if (ait->second.transport == kProtoTcp) {
        // Stream relay: write to the peer's TCP connection.
        for (const auto& [pfd, tp] : tcp_peers_) {
            if (tp->client_key == client_key && tp->peer.address == peer.address &&
                tp->peer.port == peer.port) {
                tp->conn->write(data->value.data(), data->value.size());
                ait->second.add_permission(peer, now,
                                           std::chrono::seconds(kDefaultPermissionLifetime));
                break;
            }
        }
        return;
    }

    sockaddr_storage sa;
    socklen_t sa_len = 0;
    if (!stun::endpoint_to_sockaddr(peer, sa, sa_len)) return;

    auto fit = relay_socks_.find(client_key);
    if (fit == relay_socks_.end()) return;
    fit->second.send_to(reinterpret_cast<sockaddr*>(&sa), sa_len,
                        data->value.data(), data->value.size());

    ClientAddr pa;
    std::memcpy(&pa.addr, &sa, sa_len);
    pa.len = sa_len;
    peer_addrs_[addr_key(peer)] = pa;
    ait->second.add_permission(peer, now, std::chrono::seconds(kDefaultPermissionLifetime));
}

void TurnServer::handle_channel_data(const std::vector<uint8_t>& data, const ClientConn& conn) {
    std::string client_key = addr_key(conn.peer);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) return;

    ChannelData cd;
    try {
        cd = ChannelData::decode(data);
    } catch (const std::exception&) {
        return;
    }

    auto now = SteadyClock::now();
    const std::string* peer_key = it->second.peer_for_channel(cd.channel);
    if (peer_key == nullptr) return;  // unknown channel -> drop
    if (!it->second.channel_active(cd.channel, now)) return;  // binding expired

    auto pit = peer_addrs_.find(*peer_key);
    if (pit == peer_addrs_.end()) return;  // no known peer address -> drop

    // A channel binding implies a permission, but permissions expire (5 min)
    // and are refreshed only by CreatePermission/ChannelBind/Send.
    Endpoint peer_ep =
        stun::endpoint_from_sockaddr(reinterpret_cast<const sockaddr*>(&pit->second.addr));
    if (!it->second.permitted(peer_ep, now)) return;  // stale permission -> drop

    auto fit = relay_socks_.find(client_key);
    if (fit == relay_socks_.end()) return;
    fit->second.send_to(reinterpret_cast<sockaddr*>(&pit->second.addr), pit->second.len,
                        cd.data.data(), cd.data.size());
}

void TurnServer::handle_peer_data(int relay_fd) {
    auto fit = relay_fd_to_client_.find(relay_fd);
    if (fit == relay_fd_to_client_.end()) return;
    const std::string& client_key = fit->second;

    auto ait = allocations_.find(client_key);
    if (ait == allocations_.end()) return;
    auto sit = relay_socks_.find(client_key);
    if (sit == relay_socks_.end()) return;

    std::vector<uint8_t> buffer(65536);
    sockaddr_storage peer{};
    socklen_t peer_len = sizeof(peer);
    ssize_t n = sit->second.receive_from(reinterpret_cast<sockaddr*>(&peer), &peer_len,
                                         buffer.data(), buffer.size());
    if (n < 0) return;

    Endpoint peer_ep = stun::endpoint_from_sockaddr(reinterpret_cast<sockaddr*>(&peer));
    auto now = SteadyClock::now();
    if (!ait->second.permitted(peer_ep, now)) return;  // drop

    ClientAddr pa;
    std::memcpy(&pa.addr, &peer, peer_len);
    pa.len = peer_len;
    peer_addrs_[addr_key(peer_ep)] = pa;
    // Inbound peer data does NOT refresh the permission (RFC 8656 §9): only
    // CreatePermission, ChannelBind and Send do.

    auto cit = client_conns_.find(client_key);
    if (cit == client_conns_.end()) return;
    const ClientConn& cc = cit->second;

    // ChannelData is UDP-only; TCP clients always receive Data indications.
    if (cc.kind == ClientConn::Kind::Udp) {
        auto chan = ait->second.active_channel_for_peer(peer_ep, now);
        if (chan.has_value()) {
            ChannelData cd;
            cd.channel = *chan;
            cd.data.assign(buffer.begin(), buffer.begin() + n);
            send_channel_data(cc, cd.encode());
            return;
        }
    }

    Message ind = make_data_indication(
        peer_ep, std::vector<uint8_t>(buffer.begin(), buffer.begin() + n));
    send_response(ind, cc);
}

void TurnServer::accept_client(evutil_socket_t fd, const sockaddr* addr, socklen_t len,
                               SSL_CTX* ssl_ctx) {
    auto client = std::make_unique<TcpClient>();
    client->peer = stun::endpoint_from_sockaddr(addr);
    if (ssl_ctx)
        client->conn = std::make_unique<framework::TcpConnection>(loop_.base(), ssl_ctx, fd);
    else
        client->conn = std::make_unique<framework::TcpConnection>(loop_.base(), fd);
    if (!client->conn->valid()) {
        evutil_closesocket(fd);
        return;
    }

    int cfd = client->conn->fd();
    client->conn->set_callbacks(
        [this](framework::TcpConnection& c, const uint8_t* data, size_t n) {
            on_tcp_read(c, data, n);
        },
        [this](framework::TcpConnection& c, short events) { on_tcp_event(c, events); });
    tcp_clients_[cfd] = std::move(client);
}

void TurnServer::on_tcp_read(framework::TcpConnection& conn, const uint8_t* data, size_t len) {
    auto it = tcp_clients_.find(conn.fd());
    if (it == tcp_clients_.end()) return;

    std::vector<std::vector<uint8_t>> messages;
    it->second->parser.feed(data, len, messages);
    for (auto& msg : messages) {
        Message m;
        try {
            m = Message::decode(msg);
        } catch (const std::exception& e) {
            TURN_LOG_DEBUG("turn", "tcp decode failed: %s", e.what());
            continue;
        }
        handle_stun(m, ClientConn::tcp(it->second->conn.get(), it->second->peer));
    }
}

void TurnServer::on_tcp_event(framework::TcpConnection& conn, short events) {
    if (!(events & (BEV_EVENT_EOF | BEV_EVENT_ERROR))) return;

    auto it = tcp_clients_.find(conn.fd());
    if (it == tcp_clients_.end()) return;

    std::string client_key = addr_key(it->second->peer);
    if (allocations_.count(client_key)) remove_allocation(client_key);
    tcp_clients_.erase(it);  // frees the TcpConnection (closes the fd)
}

void TurnServer::on_relay_accept(const std::string& client_key, evutil_socket_t fd,
                                 const sockaddr* addr, socklen_t len) {
    Endpoint peer_ep = stun::endpoint_from_sockaddr(addr);

    // Drop connections from peers that lack a permission (or a live allocation).
    auto ait = allocations_.find(client_key);
    if (ait == allocations_.end() || !ait->second.permitted(peer_ep, SteadyClock::now())) {
        evutil_closesocket(fd);
        return;
    }

    auto peer = std::make_unique<TcpPeer>();
    peer->peer = peer_ep;
    peer->client_key = client_key;
    peer->conn = std::make_unique<framework::TcpConnection>(loop_.base(), fd);
    if (!peer->conn->valid()) {
        evutil_closesocket(fd);
        return;
    }

    int pfd = peer->conn->fd();
    peer->conn->set_callbacks(
        [this](framework::TcpConnection& c, const uint8_t* data, size_t n) {
            on_peer_tcp_read(c, data, n);
        },
        [this](framework::TcpConnection& c, short events) { on_peer_tcp_event(c, events); });
    tcp_peers_[pfd] = std::move(peer);

    auto cit = client_conns_.find(client_key);
    if (cit != client_conns_.end())
        send_response(make_connection_attempt_indication(peer_ep), cit->second);
}

void TurnServer::on_peer_tcp_read(framework::TcpConnection& conn, const uint8_t* data,
                                  size_t len) {
    auto it = tcp_peers_.find(conn.fd());
    if (it == tcp_peers_.end()) return;

    const std::string& client_key = it->second->client_key;
    Endpoint peer_ep = it->second->peer;

    auto cit = client_conns_.find(client_key);
    if (cit == client_conns_.end()) return;

    // A DATA attribute carries a 16-bit length; split larger stream reads so
    // each indication stays within one STUN message.
    constexpr size_t kMaxDataChunk = 60000;
    for (size_t off = 0; off < len; off += kMaxDataChunk) {
        const size_t n = std::min(kMaxDataChunk, len - off);
        Message ind = make_data_indication(
            peer_ep, std::vector<uint8_t>(data + off, data + off + n));
        send_response(ind, cit->second);
    }
}

void TurnServer::on_peer_tcp_event(framework::TcpConnection& conn, short events) {
    if (!(events & (BEV_EVENT_EOF | BEV_EVENT_ERROR))) return;
    tcp_peers_.erase(conn.fd());  // closes the peer connection
}

void TurnServer::send_response(const Message& response, const ClientConn& conn) {
    // Responses to authenticated requests carry MESSAGE-INTEGRITY (RFC 8489
    // §9.2.3); indications never do.
    Message out = response;
    if (authenticated_request_ && class_of(out.type) != MessageClass::Indication)
        add_message_integrity(out, key_);

    if (conn.kind == ClientConn::Kind::Tcp) {
        if (conn.tcp_conn) conn.tcp_conn->write(frame_tcp(out.encode()));
        return;
    }
    std::vector<uint8_t> packet = out.encode();
    client_sock_.send_to(reinterpret_cast<const sockaddr*>(&conn.udp_addr), conn.udp_len,
                         packet.data(), packet.size());
}

void TurnServer::send_channel_data(const ClientConn& conn, const std::vector<uint8_t>& data) {
    if (conn.kind != ClientConn::Kind::Udp) return;
    client_sock_.send_to(reinterpret_cast<const sockaddr*>(&conn.udp_addr), conn.udp_len,
                         data.data(), data.size());
}

}  // namespace stun::turn::server
