#include "jitter_buffer.h"

#include <cstdlib>

namespace sip::media {

namespace {
// A jump this large means the sender restarted its numbering.
constexpr int kResyncDistance = 1000;
}  // namespace

JitterBuffer::JitterBuffer(std::size_t target_frames) : target_(target_frames) {}

void JitterBuffer::push(uint16_t seq, const uint8_t* data, std::size_t len) {
    int64_t index = seq;
    if (seen_) {
        const int delta = static_cast<int16_t>(
            static_cast<uint16_t>(seq - static_cast<uint16_t>(newest_)));
        if (std::abs(delta) > kResyncDistance) {
            frames_.clear();
            playing_ = false;
            priming_ = true;
            newest_ = index;
        } else {
            index = newest_ + delta;
        }
    }
    if (!seen_ || index > newest_) newest_ = index;
    seen_ = true;

    if (playing_ && index < next_) {
        ++late_;
        return;
    }
    frames_.emplace(index, std::vector<uint8_t>(data, data + len));

    while (frames_.size() > 2 * target_ + 4) {
        frames_.erase(frames_.begin());
        ++overflows_;
        if (playing_) next_ = frames_.begin()->first;
    }
}

JitterBuffer::Slot JitterBuffer::pop(std::vector<uint8_t>& frame) {
    if (priming_) {
        if (frames_.empty() || frames_.size() < target_) return Slot::kWaiting;
        priming_ = false;
        playing_ = true;
        next_ = frames_.begin()->first;
    }
    if (frames_.empty()) {
        ++underruns_;
        priming_ = true;
        return Slot::kWaiting;
    }
    const auto first = frames_.begin();
    if (first->first != next_++) {
        ++lost_;
        return Slot::kLost;
    }
    frame = std::move(first->second);
    frames_.erase(first);
    return Slot::kFrame;
}

}  // namespace sip::media
