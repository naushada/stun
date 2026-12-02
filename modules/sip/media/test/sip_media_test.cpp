#include "sip_media.h"

#include <cstdio>
#include <cstring>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_rtp_roundtrip() {
    std::fprintf(stderr, "step: create a\n");
    sip::media::MediaSession a(0);  // ephemeral: no fixed-port collisions
    std::fprintf(stderr, "step: a valid=%d port=%d\n", a.valid(), a.local_port());
    sip::media::MediaSession b(0);
    std::fprintf(stderr, "step: b valid=%d port=%d\n", b.valid(), b.local_port());

    std::fprintf(stderr, "step: set remote\n");
    a.set_remote("127.0.0.1", b.local_port());
    b.set_remote("127.0.0.1", a.local_port());

    const uint8_t payload[] = {0xde, 0xad, 0xbe, 0xef};
    std::fprintf(stderr, "step: send\n");
    int sent = a.send(payload, sizeof(payload));
    std::fprintf(stderr, "step: sent=%d\n", sent);

    uint8_t buf[64];
    std::fprintf(stderr, "step: receive\n");
    int n = b.receive(buf, sizeof(buf));
    std::fprintf(stderr, "step: received=%d\n", n);

    CHECK(sent > 0);
    CHECK(n > 0);
    bool found = false;
    for (int i = 0; i + static_cast<int>(sizeof(payload)) <= n; ++i) {
        if (std::memcmp(buf + i, payload, sizeof(payload)) == 0) {
            found = true;
            break;
        }
    }
    CHECK(found);
    std::fprintf(stderr, "step: done (found=%d)\n", found);
}

}  // namespace

int main() {
    test_rtp_roundtrip();

    if (failures == 0) {
        std::printf("All media tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
