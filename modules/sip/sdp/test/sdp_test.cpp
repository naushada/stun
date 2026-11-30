#include "sdp.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

void test_build_offer() {
    const std::string offer = sip::sdp::build_offer("127.0.0.1", 40000);
    CHECK(contains(offer, "v=0\r\n"));
    CHECK(contains(offer, "c=IN IP4 127.0.0.1\r\n"));
    CHECK(contains(offer, "m=audio 40000 RTP/AVP 0\r\n"));
    CHECK(contains(offer, "a=rtpmap:0 PCMU/8000\r\n"));
}

void test_parse_answer() {
    std::string addr;
    int port = 0;

    const std::string answer =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 40001 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n";

    CHECK(sip::sdp::parse_answer(answer, addr, port));
    CHECK(addr == "127.0.0.1");
    CHECK(port == 40001);
}

void test_roundtrip() {
    const std::string offer = sip::sdp::build_offer("192.0.2.1", 5004);
    std::string addr;
    int port = 0;
    CHECK(sip::sdp::parse_answer(offer, addr, port));
    CHECK(addr == "192.0.2.1");
    CHECK(port == 5004);
}

void test_parse_rejects_malformed() {
    std::string addr;
    int port = 0;
    CHECK(!sip::sdp::parse_answer("v=0\r\ns=-\r\n", addr, port));
}

}  // namespace

int main() {
    test_build_offer();
    test_parse_answer();
    test_roundtrip();
    test_parse_rejects_malformed();

    if (failures == 0) {
        std::printf("All sdp tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
