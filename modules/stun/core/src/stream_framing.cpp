#include "stream_framing.h"

namespace stun {

std::vector<uint8_t> frame_tcp(const std::vector<uint8_t>& message) {
    size_t len = message.size();
    std::vector<uint8_t> out;
    if (len < 256 || len >= 65536) {
        out.push_back(0x00);
        out.push_back(static_cast<uint8_t>((len >> 16) & 0xff));
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xff));
        out.push_back(static_cast<uint8_t>(len & 0xff));
    } else {
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xff));
        out.push_back(static_cast<uint8_t>(len & 0xff));
    }
    out.insert(out.end(), message.begin(), message.end());
    return out;
}

void StreamParser::feed(const uint8_t* data, size_t len, std::vector<std::vector<uint8_t>>& out) {
    buffer_.insert(buffer_.end(), data, data + len);

    size_t pos = 0;
    while (true) {
        size_t avail = buffer_.size() - pos;
        if (avail < 1) break;

        uint8_t first = buffer_[pos];
        size_t prefix_len;
        size_t message_len;
        if (first == 0x00) {
            if (avail < 4) break;
            message_len = (static_cast<size_t>(buffer_[pos + 1]) << 16) |
                          (static_cast<size_t>(buffer_[pos + 2]) << 8) |
                          static_cast<size_t>(buffer_[pos + 3]);
            prefix_len = 4;
        } else {
            if (avail < 2) break;
            message_len = (static_cast<size_t>(buffer_[pos]) << 8) | buffer_[pos + 1];
            prefix_len = 2;
        }

        if (avail < prefix_len + message_len) break;  // incomplete message

        out.emplace_back(buffer_.begin() + pos + prefix_len,
                         buffer_.begin() + pos + prefix_len + message_len);
        pos += prefix_len + message_len;
    }

    if (pos > 0) buffer_.erase(buffer_.begin(), buffer_.begin() + pos);
}

void StreamParser::feed(const std::vector<uint8_t>& data, std::vector<std::vector<uint8_t>>& out) {
    feed(data.data(), data.size(), out);
}

}  // namespace stun
