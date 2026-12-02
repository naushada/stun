#include "turn_server.h"

#include <arpa/inet.h>

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

stun::Message make_request(uint16_t method) {
    stun::Message msg;
    msg.type = stun::make_type(method, stun::MessageClass::Request);
    msg.transaction_id = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    return msg;
}

void test_error_response() {
    stun::Message req = make_request(stun::turn::kMethodAllocate);
    stun::Message resp = stun::turn::server::make_error_response(req, {400, "Bad Request"});

    CHECK(resp.type == stun::make_type(stun::turn::kMethodAllocate,
                                       stun::MessageClass::ErrorResponse));
    CHECK(resp.transaction_id == req.transaction_id);

    const stun::Attribute* attr = resp.find(stun::kAttrErrorCode);
    CHECK(attr != nullptr);
    if (attr) {
        stun::ErrorCode err = stun::decode_error_code(attr->value);
        CHECK(err.code == 400);
        CHECK(err.reason == "Bad Request");
    }
}

void test_allocate_response() {
    stun::Message req = make_request(stun::turn::kMethodAllocate);
    stun::Endpoint relayed{"127.0.0.1", 50000};
    stun::Endpoint mapped{"203.0.113.9", 40000};

    stun::Message resp =
        stun::turn::server::make_allocate_response(req, relayed, mapped, 600);

    CHECK(resp.type == stun::make_type(stun::turn::kMethodAllocate,
                                       stun::MessageClass::SuccessResponse));
    CHECK(resp.transaction_id == req.transaction_id);

    const stun::Attribute* r = resp.find(stun::turn::kAttrXorRelayedAddress);
    CHECK(r != nullptr);
    if (r) {
        stun::Endpoint e = stun::decode_mapped_address(r->value, resp.transaction_id, true);
        CHECK(e.address == "127.0.0.1");
        CHECK(e.port == 50000);
    }

    const stun::Attribute* m = resp.find(stun::kAttrXorMappedAddress);
    CHECK(m != nullptr);
    if (m) {
        stun::Endpoint e = stun::decode_mapped_address(m->value, resp.transaction_id, true);
        CHECK(e.address == "203.0.113.9");
        CHECK(e.port == 40000);
    }

    const stun::Attribute* l = resp.find(stun::turn::kAttrLifetime);
    CHECK(l != nullptr);
    if (l) {
        auto s = stun::turn::decode_lifetime(l->value);
        CHECK(s.has_value() && *s == 600);
    }
}

void test_refresh_response() {
    stun::Message req = make_request(stun::turn::kMethodRefresh);
    stun::Message resp = stun::turn::server::make_refresh_response(req, 0);

    CHECK(resp.type == stun::make_type(stun::turn::kMethodRefresh,
                                       stun::MessageClass::SuccessResponse));
    const stun::Attribute* l = resp.find(stun::turn::kAttrLifetime);
    CHECK(l != nullptr);
    if (l) {
        auto s = stun::turn::decode_lifetime(l->value);
        CHECK(s.has_value() && *s == 0);
    }
}

void test_create_permission_response() {
    stun::Message req = make_request(stun::turn::kMethodCreatePermission);
    stun::Message resp = stun::turn::server::make_create_permission_response(req);

    CHECK(resp.type == stun::make_type(stun::turn::kMethodCreatePermission,
                                       stun::MessageClass::SuccessResponse));
    CHECK(resp.attributes.empty());
}

void test_channel_bind_response() {
    stun::Message req = make_request(stun::turn::kMethodChannelBind);
    stun::Message resp = stun::turn::server::make_channel_bind_response(req, 0x4000);

    CHECK(resp.type == stun::make_type(stun::turn::kMethodChannelBind,
                                       stun::MessageClass::SuccessResponse));
    const stun::Attribute* c = resp.find(stun::turn::kAttrChannelNumber);
    CHECK(c != nullptr);
    if (c) {
        auto ch = stun::turn::decode_channel_number(c->value);
        CHECK(ch.has_value() && *ch == 0x4000);
    }
}

void test_data_indication() {
    stun::Endpoint peer{"203.0.113.5", 43210};
    std::vector<uint8_t> data{1, 2, 3, 4};

    stun::Message ind = stun::turn::server::make_data_indication(peer, data);

    CHECK(ind.type == stun::make_type(stun::turn::kMethodData, stun::MessageClass::Indication));

    const stun::Attribute* p = ind.find(stun::turn::kAttrXorPeerAddress);
    CHECK(p != nullptr);
    if (p) {
        stun::Endpoint e = stun::decode_mapped_address(p->value, ind.transaction_id, true);
        CHECK(e.address == "203.0.113.5");
        CHECK(e.port == 43210);
    }

    const stun::Attribute* d = ind.find(stun::turn::kAttrData);
    CHECK(d != nullptr && d->value == data);
}

void test_unauthorized_response() {
    stun::Message req = make_request(stun::turn::kMethodAllocate);
    stun::Message resp = stun::turn::server::make_unauthorized_response(req, "realm", "nonce123");

    CHECK(resp.type == stun::make_type(stun::turn::kMethodAllocate,
                                       stun::MessageClass::ErrorResponse));
    const stun::Attribute* err = resp.find(stun::kAttrErrorCode);
    CHECK(err != nullptr);
    if (err) CHECK(stun::decode_error_code(err->value).code == 401);

    const stun::Attribute* realm = resp.find(stun::kAttrRealm);
    CHECK(realm != nullptr &&
          std::string(realm->value.begin(), realm->value.end()) == "realm");
    const stun::Attribute* nonce = resp.find(stun::kAttrNonce);
    CHECK(nonce != nullptr &&
          std::string(nonce->value.begin(), nonce->value.end()) == "nonce123");
}

void test_stale_nonce_response() {
    stun::Message req = make_request(stun::turn::kMethodAllocate);
    stun::Message resp = stun::turn::server::make_stale_nonce_response(req, "n2");

    CHECK(resp.type == stun::make_type(stun::turn::kMethodAllocate,
                                       stun::MessageClass::ErrorResponse));
    const stun::Attribute* err = resp.find(stun::kAttrErrorCode);
    CHECK(err != nullptr);
    if (err) CHECK(stun::decode_error_code(err->value).code == 438);

    const stun::Attribute* nonce = resp.find(stun::kAttrNonce);
    CHECK(nonce != nullptr &&
          std::string(nonce->value.begin(), nonce->value.end()) == "n2");
}

void test_nonce_store() {
    using clock = std::chrono::steady_clock;
    auto now = clock::now();
    stun::turn::server::NonceStore store(std::chrono::seconds(300));

    std::string n = store.issue(now);
    CHECK(!n.empty());
    CHECK(store.validate(n, now));
    CHECK(!store.validate("unknown", now));

    // Expired nonce is rejected.
    CHECK(!store.validate(n, now + std::chrono::seconds(301)));
}

void test_nonce_store_cap() {
    using clock = std::chrono::steady_clock;
    auto now = clock::now();
    stun::turn::server::NonceStore store(std::chrono::seconds(3600));
    for (std::size_t i = 0; i < stun::turn::server::NonceStore::kMaxNonces + 10; ++i)
        store.issue(now);
    CHECK(store.size() <= stun::turn::server::NonceStore::kMaxNonces);
}

// End-to-end: unauthenticated Allocate gets a 401 challenge; the authenticated
// retry gets a success response whose MESSAGE-INTEGRITY verifies.
void test_allocate_auth_roundtrip() {
    using namespace std::chrono;

    stun::turn::server::TurnConfig cfg;
    cfg.port = 0;  // ephemeral
    cfg.tls_port = 0;
    cfg.realm = "realm";
    cfg.username = "user";
    cfg.password = "pass";
    const auto key = stun::message_integrity_key("user", "realm", "pass");

    stun::turn::server::TurnServer server(cfg);
    std::thread runner([&] { server.run_for(milliseconds(1500)); });

    uint16_t port = 0;
    for (int i = 0; i < 100 && port == 0; ++i) {
        port = server.bound_port();
        std::this_thread::sleep_for(milliseconds(10));
    }
    CHECK(port != 0);

    framework::UdpSocket sock(AF_INET);
    CHECK(sock.bind(0));
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons(port);

    auto send_recv = [&](const std::vector<uint8_t>& packet) -> std::optional<stun::Message> {
        if (sock.send_to(reinterpret_cast<sockaddr*>(&dst), sizeof(dst), packet.data(),
                         packet.size()) < 0)
            return std::nullopt;
        std::optional<stun::Message> out;
        framework::EventLoop loop;
        loop.add_read(sock.fd(), [&](int) {
            std::vector<uint8_t> buf(2048);
            sockaddr_storage from{};
            socklen_t from_len = sizeof(from);
            ssize_t n = sock.receive_from(reinterpret_cast<sockaddr*>(&from), &from_len,
                                          buf.data(), buf.size());
            if (n > 0) {
                try {
                    out = stun::Message::decode(
                        std::vector<uint8_t>(buf.begin(), buf.begin() + n));
                } catch (...) {
                }
            }
            loop.stop();
        });
        loop.run_for(milliseconds(500));
        loop.remove_read(sock.fd());
        return out;
    };

    stun::Message request;
    request.type = stun::make_type(stun::turn::kMethodAllocate,
                                   stun::MessageClass::Request);
    request.transaction_id = stun::random_transaction_id();
    request.add_attribute(stun::turn::kAttrRequestedTransport,
                          stun::turn::encode_requested_transport(stun::turn::kProtoUdp));

    auto challenge = send_recv(request.encode());
    CHECK(challenge.has_value());
    const stun::Attribute* err = challenge ? challenge->find(stun::kAttrErrorCode) : nullptr;
    CHECK(err != nullptr && stun::decode_error_code(err->value).code == 401);
    CHECK(challenge && challenge->find(stun::kAttrMessageIntegrity) == nullptr);
    const stun::Attribute* nonce = challenge ? challenge->find(stun::kAttrNonce) : nullptr;
    CHECK(nonce != nullptr);

    request.transaction_id = stun::random_transaction_id();
    request.add_attribute(stun::kAttrUsername,
                          std::vector<uint8_t>({'u', 's', 'e', 'r'}));
    request.add_attribute(stun::kAttrRealm, std::vector<uint8_t>({'r', 'e', 'a', 'l', 'm'}));
    if (nonce) request.add_attribute(stun::kAttrNonce, nonce->value);
    stun::add_message_integrity(request, key);

    auto response = send_recv(request.encode());
    CHECK(response.has_value());
    if (response) {
        CHECK(response->type == stun::make_type(stun::turn::kMethodAllocate,
                                                stun::MessageClass::SuccessResponse));
        CHECK(response->find(stun::turn::kAttrXorRelayedAddress) != nullptr);
        const stun::Attribute* mi = response->find(stun::kAttrMessageIntegrity);
        CHECK(mi != nullptr);
        CHECK(stun::verify_message_integrity(*response, key));
    }

    runner.join();
}

void test_connection_attempt_indication() {
    stun::Endpoint peer{"203.0.113.9", 40000};
    stun::Message ind = stun::turn::server::make_connection_attempt_indication(peer);

    CHECK(ind.type == stun::make_type(stun::turn::kMethodData, stun::MessageClass::Indication));
    const stun::Attribute* xp = ind.find(stun::turn::kAttrXorPeerAddress);
    CHECK(xp != nullptr);
    if (xp) {
        stun::Endpoint e = stun::decode_mapped_address(xp->value, ind.transaction_id, true);
        CHECK(e.address == "203.0.113.9");
        CHECK(e.port == 40000);
    }
    const stun::Attribute* ca = ind.find(stun::turn::kAttrConnectionAttempt);
    CHECK(ca != nullptr && ca->value.empty());
}

}  // namespace

int main() {
    test_error_response();
    test_allocate_response();
    test_refresh_response();
    test_create_permission_response();
    test_channel_bind_response();
    test_data_indication();
    test_unauthorized_response();
    test_stale_nonce_response();
    test_nonce_store();
    test_nonce_store_cap();
    test_allocate_auth_roundtrip();
    test_connection_attempt_indication();

    if (failures == 0) {
        std::printf("All turn server tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
