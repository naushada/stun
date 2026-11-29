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

// --- TurnServer -------------------------------------------------------------

TurnServer::TurnServer(std::string relay_address, uint16_t port, std::string realm,
                       std::string username, std::string password)
    : relay_address_(std::move(relay_address)),
      port_(port),
      realm_(std::move(realm)),
      username_(std::move(username)) {
    key_ = message_integrity_key(username_, realm_, password);
}

int TurnServer::run() {
    if (!client_sock_.open(AF_INET)) {
        TURN_LOG_ERROR("turn", "socket failed");
        return 1;
    }
    if (!client_sock_.bind(port_)) {
        TURN_LOG_ERROR("turn", "bind failed on udp/%u", static_cast<unsigned>(port_));
        return 1;
    }

    TURN_LOG_NOTICE("turn", "listening on udp/%u, relay address %s",
                    static_cast<unsigned>(port_), relay_address_.c_str());

    loop_.add_read(client_sock_.fd(), [this](int) { handle_client_readable(); });
    loop_.add_timer(std::chrono::seconds(1), [this] { expire_allocations(); });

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
                    reinterpret_cast<sockaddr*>(&from), from_len);
}

void TurnServer::expire_allocations() {
    auto now = SteadyClock::now();
    std::vector<std::string> to_remove;
    for (const auto& [key, alloc] : allocations_)
        if (alloc.expired(now)) to_remove.push_back(key);
    for (const auto& key : to_remove) remove_allocation(key);
}

void TurnServer::remove_allocation(const std::string& client_key) {
    auto sit = relay_socks_.find(client_key);
    if (sit != relay_socks_.end()) {
        loop_.remove_read(sit->second.fd());
        relay_fd_to_client_.erase(sit->second.fd());
        relay_socks_.erase(sit);  // UdpSocket destructor closes the fd
    }
    allocations_.erase(client_key);
    client_addrs_.erase(client_key);
    TURN_LOG_INFO("turn", "removed allocation for %s", client_key.c_str());
}

framework::UdpSocket TurnServer::create_relay_socket() {
    framework::UdpSocket sock(AF_INET);
    if (!sock.valid()) return framework::UdpSocket();
    if (!sock.bind(0)) return framework::UdpSocket();  // destructor closes on failure
    return sock;
}

void TurnServer::handle_datagram(const std::vector<uint8_t>& data, const sockaddr* from,
                                 socklen_t from_len) {
    if (data.empty()) return;
    if (looks_like_channel_data(data[0])) {
        handle_channel_data(data, from, from_len);
        return;
    }

    Message msg;
    try {
        msg = Message::decode(data);
    } catch (const std::exception& e) {
        TURN_LOG_DEBUG("turn", "decode failed: %s", e.what());
        return;
    }
    handle_stun(msg, from, from_len);
}

void TurnServer::handle_stun(const Message& msg, const sockaddr* from, socklen_t from_len) {
    MessageClass cls = class_of(msg.type);
    uint16_t method = method_of(msg.type);

    if (cls == MessageClass::Indication) {
        if (method == kMethodSend) {
            Endpoint client = stun::endpoint_from_sockaddr(from);
            handle_send_indication(msg, addr_key(client));
        }
        return;
    }

    if (cls != MessageClass::Request) return;  // ignore responses and unknown classes

    // Requests must authenticate with long-term credentials.
    if (auto challenge = authenticate(msg)) {
        send_response(*challenge, from, from_len);
        return;
    }

    switch (method) {
    case kMethodAllocate:
        handle_allocate(msg, from, from_len);
        break;
    case kMethodRefresh:
        handle_refresh(msg, from, from_len);
        break;
    case kMethodCreatePermission:
        handle_create_permission(msg, from, from_len);
        break;
    case kMethodChannelBind:
        handle_channel_bind(msg, from, from_len);
        break;
    default:
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
    }
}

void TurnServer::handle_allocate(const Message& msg, const sockaddr* from, socklen_t from_len) {
    const Attribute* rt = msg.find(kAttrRequestedTransport);
    if (rt == nullptr) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
        return;
    }
    auto proto = decode_requested_transport(rt->value);
    if (!proto.has_value() || *proto != kProtoUdp) {
        send_response(make_error_response(msg, ErrorCode{442, "Unsupported Transport Protocol"}),
                      from, from_len);
        return;
    }

    Endpoint client = stun::endpoint_from_sockaddr(from);
    std::string client_key = addr_key(client);
    if (allocations_.count(client_key)) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), from,
                      from_len);
        return;
    }

    framework::UdpSocket relay_sock = create_relay_socket();
    if (!relay_sock.valid()) {
        send_response(make_error_response(msg, ErrorCode{500, "Server Error"}), from, from_len);
        return;
    }

    uint16_t relayed_port = 0;
    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    if (relay_sock.local_address(reinterpret_cast<sockaddr*>(&bound), &bound_len))
        relayed_port = ntohs(bound.sin_port);

    Allocation alloc;
    alloc.client_key = client_key;
    alloc.relayed_port = relayed_port;
    alloc.expires_at = SteadyClock::now() + std::chrono::seconds(kDefaultAllocationLifetime);

    allocations_[client_key] = alloc;
    relay_socks_.emplace(client_key, std::move(relay_sock));
    int relay_fd = relay_socks_.at(client_key).fd();
    relay_fd_to_client_[relay_fd] = client_key;
    loop_.add_read(relay_fd, [this](int fd) { handle_peer_data(fd); });

    ClientAddr ca;
    std::memcpy(&ca.addr, from, from_len);
    ca.len = from_len;
    client_addrs_[client_key] = ca;

    Endpoint relayed{relay_address_, relayed_port, kFamilyIPv4};
    send_response(make_allocate_response(msg, relayed, client, kDefaultAllocationLifetime), from,
                  from_len);
    TURN_LOG_INFO("turn", "allocated relay %s:%u for %s", relay_address_.c_str(),
                  static_cast<unsigned>(relayed_port), client_key.c_str());
}

void TurnServer::handle_refresh(const Message& msg, const sockaddr* from, socklen_t from_len) {
    Endpoint client = stun::endpoint_from_sockaddr(from);
    std::string client_key = addr_key(client);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), from,
                      from_len);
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
        send_response(make_refresh_response(msg, 0), from, from_len);
        return;
    }

    it->second.expires_at = SteadyClock::now() + std::chrono::seconds(lifetime);
    send_response(make_refresh_response(msg, lifetime), from, from_len);
}

void TurnServer::handle_create_permission(const Message& msg, const sockaddr* from,
                                          socklen_t from_len) {
    Endpoint client = stun::endpoint_from_sockaddr(from);
    std::string client_key = addr_key(client);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), from,
                      from_len);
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
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
        return;
    }
    send_response(make_create_permission_response(msg), from, from_len);
}

void TurnServer::handle_channel_bind(const Message& msg, const sockaddr* from,
                                     socklen_t from_len) {
    Endpoint client = stun::endpoint_from_sockaddr(from);
    std::string client_key = addr_key(client);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) {
        send_response(make_error_response(msg, ErrorCode{437, "Allocation Mismatch"}), from,
                      from_len);
        return;
    }

    const Attribute* cn = msg.find(kAttrChannelNumber);
    const Attribute* xp = msg.find(kAttrXorPeerAddress);
    if (cn == nullptr || xp == nullptr) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
        return;
    }

    auto channel = decode_channel_number(cn->value);
    if (!channel.has_value() || *channel < kChannelMin || *channel > kChannelMax) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
        return;
    }

    Endpoint peer;
    try {
        peer = decode_mapped_address(xp->value, msg.transaction_id, true);
    } catch (const std::exception&) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
        return;
    }

    auto now = SteadyClock::now();
    if (!it->second.bind_channel(*channel, peer, now,
                                 std::chrono::seconds(kDefaultPermissionLifetime))) {
        send_response(make_error_response(msg, ErrorCode{400, "Bad Request"}), from, from_len);
        return;
    }

    // Remember the peer's address so client->peer ChannelData can be relayed.
    ClientAddr pa;
    if (stun::endpoint_to_sockaddr(peer, pa.addr, pa.len)) peer_addrs_[addr_key(peer)] = pa;

    send_response(make_channel_bind_response(msg, *channel), from, from_len);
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

    sockaddr_storage sa;
    socklen_t sa_len = 0;
    if (!stun::endpoint_to_sockaddr(peer, sa, sa_len)) return;

    auto fit = relay_socks_.find(client_key);
    if (fit == relay_socks_.end()) return;
    fit->second.send_to(reinterpret_cast<sockaddr*>(&sa), sa_len,
                        data->value.data(), data->value.size());

    // Cache the peer address and refresh the permission on activity.
    ClientAddr pa;
    std::memcpy(&pa.addr, &sa, sa_len);
    pa.len = sa_len;
    peer_addrs_[addr_key(peer)] = pa;
    ait->second.add_permission(peer, now, std::chrono::seconds(kDefaultPermissionLifetime));
}

void TurnServer::handle_channel_data(const std::vector<uint8_t>& data, const sockaddr* from,
                                     socklen_t from_len) {
    Endpoint client = stun::endpoint_from_sockaddr(from);
    std::string client_key = addr_key(client);
    auto it = allocations_.find(client_key);
    if (it == allocations_.end()) return;

    ChannelData cd;
    try {
        cd = ChannelData::decode(data);
    } catch (const std::exception&) {
        return;
    }

    const std::string* peer_key = it->second.peer_for_channel(cd.channel);
    if (peer_key == nullptr) return;  // unknown channel -> drop

    auto pit = peer_addrs_.find(*peer_key);
    if (pit == peer_addrs_.end()) return;  // no known peer address -> drop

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

    // Cache the peer address and refresh the permission on activity.
    ClientAddr pa;
    std::memcpy(&pa.addr, &peer, peer_len);
    pa.len = peer_len;
    peer_addrs_[addr_key(peer_ep)] = pa;
    ait->second.add_permission(peer_ep, now, std::chrono::seconds(kDefaultPermissionLifetime));

    auto cit = client_addrs_.find(client_key);
    if (cit == client_addrs_.end()) return;

    auto chan = ait->second.channel_for_peer(peer_ep);
    if (chan.has_value()) {
        ChannelData cd;
        cd.channel = *chan;
        cd.data.assign(buffer.begin(), buffer.begin() + n);
        send_to(reinterpret_cast<sockaddr*>(&cit->second.addr), cit->second.len, cd.encode());
    } else {
        Message ind = make_data_indication(
            peer_ep, std::vector<uint8_t>(buffer.begin(), buffer.begin() + n));
        send_response(ind, reinterpret_cast<sockaddr*>(&cit->second.addr), cit->second.len);
    }
}

void TurnServer::send_to(const sockaddr* to, socklen_t to_len,
                         const std::vector<uint8_t>& data) {
    client_sock_.send_to(to, to_len, data.data(), data.size());
}

void TurnServer::send_response(const Message& response, const sockaddr* to, socklen_t to_len) {
    std::vector<uint8_t> packet = response.encode();
    client_sock_.send_to(to, to_len, packet.data(), packet.size());
}

}  // namespace stun::turn::server
