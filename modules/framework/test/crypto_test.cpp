#include "crypto.h"

#include <cstdio>
#include <string>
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

#define CHECK_HEX(actual, expected) CHECK(framework::hex_encode(actual) == (expected))

void test_md5() {
    CHECK_HEX(framework::md5(""), "d41d8cd98f00b204e9800998ecf8427e");
    CHECK_HEX(framework::md5("abc"), "900150983cd24fb0d6963f7d28e17f72");
    CHECK_HEX(framework::md5("The quick brown fox jumps over the lazy dog"),
              "9e107d9d372bb6826bd81d3542a419d6");
}

void test_hmac_sha1() {
    // RFC 2202 test case 2.
    std::vector<uint8_t> key = {'J', 'e', 'f', 'e'};
    CHECK_HEX(framework::hmac_sha1(key, "what do ya want for nothing?"),
              "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
}

void test_random_and_hex() {
    auto r = framework::random_bytes(16);
    CHECK(r.size() == 16);
    CHECK(framework::hex_encode(r).size() == 32);
    CHECK(framework::random_bytes(16) != r);  // overwhelmingly likely to differ
}

}  // namespace

int main() {
    test_md5();
    test_hmac_sha1();
    test_random_and_hex();

    if (failures == 0) {
        std::printf("All crypto tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
