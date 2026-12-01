#include "sip_client.h"

#include <chrono>
#include <cstdio>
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
    config.from = "sip:alice@example.com";
    config.registrar = "sip:example.com";

    {
        sip::client::SipClient client(std::move(config));
        CHECK(client.valid());
    }
    // destroyed cleanly
}

// Loopback: a caller places a call with an SDP offer, a callee answers it with
// an SDP answer, and the caller releases with BYE. Sofia-SIP binds each su_root
// to one thread, so each client is constructed and driven in the same thread.
void test_answer_incoming_call() {
    bool answered = false;
    std::thread callee_thread([&]() {
        sip::client::Config callee_cfg;
        callee_cfg.from = "sip:bob@127.0.0.1";
        callee_cfg.local_url = "sip:bob@127.0.0.1:5091";

        sip::client::SipClient callee(std::move(callee_cfg));
        if (!callee.valid()) return;
        answered = callee.answer(std::chrono::seconds(15));
    });

    // Let the callee bind and enter its wait before the caller dials.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    sip::client::Config caller_cfg;
    caller_cfg.from = "sip:alice@127.0.0.1";
    caller_cfg.local_url = "sip:alice@127.0.0.1:5090";

    sip::client::SipClient caller(std::move(caller_cfg));
    CHECK(caller.valid());

    bool placed = caller.call("sip:bob@127.0.0.1:5091");

    callee_thread.join();

    CHECK(placed);
    CHECK(answered);
}

}  // namespace

int main() {
    test_construct_destroy();
    test_answer_incoming_call();

    if (failures == 0) {
        std::printf("All sip client tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
