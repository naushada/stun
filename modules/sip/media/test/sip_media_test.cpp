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

// The peer's SDP port is wrong when its NAT maps each destination differently:
// replies must go to where its packets really come from.
void test_symmetric_rtp() {
    sip::media::MediaSession a(0);
    sip::media::MediaSession b(0);
    CHECK(a.valid() && b.valid());
    a.set_remote("127.0.0.1", 9);  // advertised, but nobody there is b
    b.set_remote("127.0.0.1", a.local_port());

    const uint8_t payload[160] = {0};
    uint8_t buf[2048];
    // As in a real call, a starts sending to the SDP address before it has
    // heard anything; that packet is lost and must not stop a switching later.
    CHECK(a.send(payload, sizeof(payload)) > 0);
    CHECK(b.try_receive(buf, sizeof(buf)) == 0);

    CHECK(b.send(payload, sizeof(payload)) > 0);
    CHECK(a.receive(buf, sizeof(buf)) > 0);

    CHECK(a.send(payload, sizeof(payload)) > 0);
    CHECK(b.receive(buf, sizeof(buf)) > 0);
}

void test_port_pair_in_range() {
    sip::media::MediaSession a(0);
    sip::media::MediaSession b(0);
    for (const auto* s : {&a, &b}) {
        CHECK(s->valid());
        CHECK(s->local_port() >= 30000 && s->local_port() < 40000);
        CHECK(s->local_port() % 2 == 0);
        CHECK(s->rtcp_port() == s->local_port() + 1);
    }
    CHECK(a.local_port() != b.local_port());
}

// A range with room for one pair: the second session must fail, not share the
// port or fall outside the range.
void test_port_range_exhausted() {
    const sip::media::PortRange range{41000, 41001};
    sip::media::MediaSession a(0, range);
    CHECK(a.valid() && a.local_port() == 41000 && a.rtcp_port() == 41001);
    sip::media::MediaSession b(0, range);
    CHECK(!b.valid());
}

}  // namespace

int main() {
    test_rtp_roundtrip();
    test_symmetric_rtp();
    test_port_pair_in_range();
    test_port_range_exhausted();

    if (failures == 0) {
        std::printf("All media tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
