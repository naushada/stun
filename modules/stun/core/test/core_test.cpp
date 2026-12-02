#include "stun.h"
#include "stream_framing.h"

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

void test_message_roundtrip() {
    stun::Message msg;
    msg.type = stun::kBindingResponse;
    msg.transaction_id = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    msg.add_attribute(0x0001, {0xde, 0xad, 0xbe, 0xef});

    std::vector<uint8_t> bytes = msg.encode();
    stun::Message decoded = stun::Message::decode(bytes);

    CHECK(decoded.type == stun::kBindingResponse);
    CHECK(decoded.transaction_id == msg.transaction_id);
    CHECK(decoded.attributes.size() == 1);
    CHECK(decoded.attributes[0].type == 0x0001);
    CHECK(decoded.attributes[0].value == std::vector<uint8_t>({0xde, 0xad, 0xbe, 0xef}));
}

void test_xor_mapped_ipv4() {
    stun::TransactionId id{};
    for (size_t i = 0; i < id.size(); ++i) id[i] = static_cast<uint8_t>(i);

    stun::Endpoint in{"192.0.2.1", 32853};
    std::vector<uint8_t> value = stun::encode_xor_mapped_address(in, id);
    stun::Endpoint out = stun::decode_mapped_address(value, id, /*xor=*/true);
    CHECK(out.address == "192.0.2.1");
    CHECK(out.port == 32853);
    CHECK(out.family == stun::kFamilyIPv4);
}

void test_xor_mapped_ipv6() {
    stun::TransactionId id{};
    for (size_t i = 0; i < id.size(); ++i) id[i] = static_cast<uint8_t>(0xAA + i);

    stun::Endpoint in{"2001:db8::1", 9};
    std::vector<uint8_t> value = stun::encode_xor_mapped_address(in, id);
    stun::Endpoint out = stun::decode_mapped_address(value, id, /*xor=*/true);
    CHECK(out.address == "2001:db8::1");
    CHECK(out.port == 9);
    CHECK(out.family == stun::kFamilyIPv6);
}

void test_type_encoding() {
    using stun::MessageClass;
    // (method, class, expected wire type) vectors from RFC 8489 §6 and RFC 8656 §5.
    struct Vec {
        uint16_t method;
        MessageClass cls;
        uint16_t type;
    };
    const Vec vecs[] = {
        {0x001, MessageClass::Request,         0x0001},  // Binding request
        {0x001, MessageClass::SuccessResponse, 0x0101},  // Binding success
        {0x001, MessageClass::ErrorResponse,   0x0111},  // Binding error
        {0x003, MessageClass::Request,         0x0003},  // Allocate request
        {0x003, MessageClass::SuccessResponse, 0x0103},  // Allocate success
        {0x006, MessageClass::Indication,      0x0016},  // Send indication
        {0x007, MessageClass::Indication,      0x0017},  // Data indication
        {0x008, MessageClass::Request,         0x0008},  // CreatePermission request
        {0x009, MessageClass::Request,         0x0009},  // ChannelBind request
    };
    for (const auto& v : vecs) {
        CHECK(stun::make_type(v.method, v.cls) == v.type);
        CHECK(stun::method_of(v.type) == v.method);
        CHECK(stun::class_of(v.type) == v.cls);
    }
}

void test_error_code_roundtrip() {
    stun::ErrorCode in{400, "Bad Request"};
    std::vector<uint8_t> value = stun::encode_error_code(in);
    CHECK(value.size() == 4 + in.reason.size());
    CHECK(value[0] == 0 && value[1] == 0);  // reserved
    CHECK(value[2] == 4);                   // class = 400 / 100
    CHECK(value[3] == 0);                   // number = 400 % 100
    CHECK(std::string(value.begin() + 4, value.end()) == "Bad Request");

    stun::ErrorCode out = stun::decode_error_code(value);
    CHECK(out.code == 400);
    CHECK(out.reason == "Bad Request");

    stun::ErrorCode in2{437, "Allocation Mismatch"};
    std::vector<uint8_t> v2 = stun::encode_error_code(in2);
    CHECK(v2[2] == 4 && v2[3] == 37);
    stun::ErrorCode out2 = stun::decode_error_code(v2);
    CHECK(out2.code == 437);
    CHECK(out2.reason == "Allocation Mismatch");
}

std::vector<uint8_t> from_hex(const std::string& hex) {
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return c - 'A' + 10;
    };
    std::vector<uint8_t> out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
    return out;
}

// RFC 5769 test vectors: MESSAGE-INTEGRITY is computed over the header with
// its length adjusted to include MI, plus the attributes preceding MI.
void test_message_integrity_rfc5769() {
    // §2.1 — short-term credentials; the message also carries a trailing
    // FINGERPRINT, which must be excluded from the HMAC input.
    stun::Message short_term = stun::Message::decode(from_hex(
        "000100582112a442b7e7a701bc34d686fa87dfae"
        "802200105354554e207465737420636c69656e74"
        "002400046e0001ff"
        "80290008932ff9b151263b36"
        "000600096576746a3a68367659202020"
        "000800149aeaa70cbfd8cb56781ef2b5b2d3f249c1b571a2"
        "80280004e57a3bcf"));
    const std::vector<uint8_t> password = {'V', 'O', 'k', 'J', 'x', 'b', 'R', 'l',
                                           '1', 'R', 'm', 'T', 'x', 'U', 'k', '/',
                                           'W', 'v', 'J', 'x', 'B', 't'};
    CHECK(stun::verify_message_integrity(short_term, password));

    // Attributes after MESSAGE-INTEGRITY are not covered: tampering with the
    // FINGERPRINT (the last 4 raw bytes) must not break verification.
    short_term.raw.back() ^= 0xff;
    CHECK(stun::verify_message_integrity(short_term, password));

    // §2.4 — long-term credentials, keyed by MD5(username:realm:password).
    stun::Message long_term = stun::Message::decode(from_hex(
        "000100602112a44278ad3433c6ad72c029da412e"
        "00060012e3839ee38388e383aae38383e382afe382b90000"
        "0015001c662f2f3439396b39353464364f4c33346f4c39465354767936347341"
        "0014000b6578616d706c652e6f726700"
        "00080014f67024656dd64a3e02b8e0712e85c9a28ca89666"));
    const std::string username =
        "\xe3\x83\x9e\xe3\x83\x88\xe3\x83\xaa\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xb9";
    CHECK(stun::verify_message_integrity(
        long_term, stun::message_integrity_key(username, "example.org", "TheMatrIX")));
}

void test_message_integrity() {
    std::vector<uint8_t> key = stun::message_integrity_key("user", "realm", "pass");
    CHECK(key.size() == 16);

    stun::Message msg;
    msg.type = stun::make_type(0x003, stun::MessageClass::Request);  // Allocate
    msg.transaction_id = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    msg.add_attribute(stun::kAttrUsername, {'u', 's', 'e', 'r'});

    stun::add_message_integrity(msg, key);
    CHECK(msg.find(stun::kAttrMessageIntegrity) != nullptr);
    CHECK(stun::verify_message_integrity(msg, key));

    // Tampering with any covered attribute must break the integrity check.
    msg.attributes[0].value[0] ^= 0xff;
    CHECK(!stun::verify_message_integrity(msg, key));

    // A different key must not verify.
    stun::Message m2;
    m2.type = stun::make_type(0x003, stun::MessageClass::Request);
    m2.transaction_id = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    stun::add_message_integrity(m2, key);
    CHECK(!stun::verify_message_integrity(m2,
                                          stun::message_integrity_key("user", "realm", "wrong")));
}

void test_stream_framing() {
    // < 256 octets -> 4-octet prefix (first octet 0x00).
    std::vector<uint8_t> small(20, 0xab);
    std::vector<uint8_t> framed = stun::frame_tcp(small);
    CHECK(framed.size() == 4 + 20);
    CHECK(framed[0] == 0x00 && framed[1] == 0x00 && framed[2] == 0x00 && framed[3] == 20);

    // 256..65535 -> 2-octet prefix.
    std::vector<uint8_t> mid(300, 0xcd);
    framed = stun::frame_tcp(mid);
    CHECK(framed.size() == 2 + 300);
    CHECK(framed[0] == 0x01 && framed[1] == 0x2c);  // 300 == 0x012c

    // Byte-by-byte feed round-trips a single message.
    stun::StreamParser parser;
    std::vector<std::vector<uint8_t>> out;
    for (size_t i = 0; i < framed.size(); ++i) parser.feed(&framed[i], 1, out);
    CHECK(out.size() == 1 && out[0] == mid);

    // Two messages (4-octet then 2-octet) fed in one chunk.
    std::vector<uint8_t> two = stun::frame_tcp(small);
    std::vector<uint8_t> second = stun::frame_tcp(mid);
    two.insert(two.end(), second.begin(), second.end());
    stun::StreamParser p2;
    std::vector<std::vector<uint8_t>> out2;
    p2.feed(two, out2);
    CHECK(out2.size() == 2);
    CHECK(out2[0] == small && out2[1] == mid);

    // A truncated large message emits nothing, then completes on the next feed.
    std::vector<uint8_t> big(70000, 0xee);
    std::vector<uint8_t> big_frame = stun::frame_tcp(big);  // 4-octet prefix
    CHECK(big_frame[0] == 0x00);
    stun::StreamParser p3;
    std::vector<std::vector<uint8_t>> out3;
    p3.feed(big_frame.data(), big_frame.size() - 1, out3);
    CHECK(out3.empty());
    p3.feed(&big_frame[big_frame.size() - 1], 1, out3);
    CHECK(out3.size() == 1 && out3[0] == big);
}

}  // namespace

int main() {
    test_message_roundtrip();
    test_xor_mapped_ipv4();
    test_xor_mapped_ipv6();
    test_type_encoding();
    test_error_code_roundtrip();
    test_message_integrity();
    test_message_integrity_rfc5769();
    test_stream_framing();

    if (failures == 0) {
        std::printf("All core tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
