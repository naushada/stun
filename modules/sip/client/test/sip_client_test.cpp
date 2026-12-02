#include "local_addr.h"
#include "sip_client.h"
#include "udp_socket.h"

#include <arpa/inet.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_construct_destroy() {
    sip::client::Config config;
    config.from = "sip:alice@127.0.0.1";
    config.registrar = "sip:127.0.0.1";  // loopback: exercises host auto-derivation

    {
        sip::client::SipClient client(std::move(config));
        CHECK(client.valid());
    }
    // destroyed cleanly
}

// Loopback: a caller places a call with an SDP offer, a callee answers it with
// an SDP answer, and the caller releases with BYE. Sofia-SIP binds each su_root
// to one thread, so each client is constructed and driven in the same thread.
// Two distinct ephemeral UDP ports, chosen while both sockets are still bound
// (avoids fixed-port collisions with other processes).
std::pair<uint16_t, uint16_t> ephemeral_ports() {
    framework::UdpSocket a(AF_INET);
    framework::UdpSocket b(AF_INET);
    if (!a.bind(0) || !b.bind(0)) return {0, 0};
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (!a.local_address(reinterpret_cast<sockaddr*>(&addr), &len)) return {0, 0};
    const uint16_t p1 = ntohs(addr.sin_port);
    len = sizeof(addr);
    if (!b.local_address(reinterpret_cast<sockaddr*>(&addr), &len)) return {0, 0};
    return {p1, ntohs(addr.sin_port)};
}

void test_answer_incoming_call() {
    const auto [caller_port, callee_port] = ephemeral_ports();
    CHECK(caller_port != 0 && callee_port != 0 && caller_port != callee_port);
    if (caller_port == 0 || callee_port == 0) return;

    bool answered = false;
    std::thread callee_thread([&]() {
        sip::client::Config callee_cfg;
        callee_cfg.from = "sip:bob@127.0.0.1";
        callee_cfg.local_url = "sip:bob@127.0.0.1:" + std::to_string(callee_port);

        sip::client::SipClient callee(std::move(callee_cfg));
        if (!callee.valid()) return;
        answered = callee.answer(std::chrono::seconds(15));
    });

    // Let the callee bind and enter its wait before the caller dials.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    sip::client::Config caller_cfg;
    caller_cfg.from = "sip:alice@127.0.0.1";
    caller_cfg.local_url = "sip:alice@127.0.0.1:" + std::to_string(caller_port);

    sip::client::SipClient caller(std::move(caller_cfg));
    CHECK(caller.valid());

    bool placed = caller.call("sip:bob@127.0.0.1:" + std::to_string(callee_port));

    callee_thread.join();

    CHECK(placed);
    CHECK(answered);
}

void test_interface_ipv4() {
    // A bogus interface has no address.
    CHECK(!sip::client::interface_ipv4("__no_such_interface__").has_value());

    // The loopback interface is named "lo" on Linux and "lo0" on macOS; require
    // at least one to resolve to 127.0.0.1.
    const auto lo = sip::client::interface_ipv4("lo");
    const auto lo0 = sip::client::interface_ipv4("lo0");
    CHECK((lo && *lo == "127.0.0.1") || (lo0 && *lo0 == "127.0.0.1"));
}

void test_local_address_for() {
    // Connecting a UDP socket to loopback and reading getsockname() must yield
    // 127.0.0.1 on every platform.
    const auto ip = sip::client::local_address_for("127.0.0.1", "5060");
    CHECK(ip.has_value());
    if (ip) CHECK(*ip == "127.0.0.1");
}

}  // namespace

int main() {
    test_construct_destroy();
    test_answer_incoming_call();
    test_interface_ipv4();
    test_local_address_for();

    if (failures == 0) {
        std::printf("All sip client tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
