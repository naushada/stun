// stream_framing.h — STUN message framing over stream transports (TCP/TLS),
// RFC 8489 §7.2.2.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace stun {

// Prefix `message` with the stream length field: 2 octets for lengths
// 256..65535, and 4 octets (first octet 0x00) for lengths < 256 or >= 65536.
std::vector<uint8_t> frame_tcp(const std::vector<uint8_t>& message);

// Incremental parser that reassembles length-prefixed messages from a byte
// stream. Feed bytes; complete message bodies (prefix stripped) are appended
// to `out`. Truncated trailing bytes are buffered for the next feed.
class StreamParser {
public:
    void feed(const uint8_t* data, size_t len, std::vector<std::vector<uint8_t>>& out);
    void feed(const std::vector<uint8_t>& data, std::vector<std::vector<uint8_t>>& out);

private:
    std::vector<uint8_t> buffer_;
};

}  // namespace stun
