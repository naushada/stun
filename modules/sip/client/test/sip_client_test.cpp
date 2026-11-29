#include "sip_client.h"

#include <cstdio>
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

}  // namespace

int main() {
    test_construct_destroy();

    if (failures == 0) {
        std::printf("All sip client tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
