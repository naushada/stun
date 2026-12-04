// jitter_buffer.h — a fixed-delay RTP playout buffer. No sockets, threads or
// clocks: push() on arrival, pop() once per 20 ms playout slot.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace sip::media {

class JitterBuffer {
public:
    enum class Slot {
        kFrame,    // play the returned payload
        kLost,     // its packet is missing: play silence for this slot
        kWaiting,  // building up the delay: nothing to play
    };

    // Playout starts once `target_frames` packets are held, which is the delay
    // added and the longest stall that goes unheard.
    explicit JitterBuffer(std::size_t target_frames);

    // Store an arriving packet. Duplicates and packets whose slot has already
    // passed are dropped; beyond 2 * target + 4 the oldest is dropped.
    void push(uint16_t seq, const uint8_t* data, std::size_t len);

    // The next playout slot; `frame` is filled only for kFrame.
    Slot pop(std::vector<uint8_t>& frame);

    std::size_t depth() const { return frames_.size(); }
    std::size_t lost() const { return lost_; }
    std::size_t late() const { return late_; }
    std::size_t underruns() const { return underruns_; }
    std::size_t overflows() const { return overflows_; }

private:
    std::size_t target_;
    // Keyed by sequence number extended past its 16-bit wrap.
    std::map<int64_t, std::vector<uint8_t>> frames_;
    int64_t newest_ = 0;
    int64_t next_ = 0;  // the slot due next, once playing_
    bool seen_ = false;
    bool playing_ = false;  // next_ is meaningful
    bool priming_ = true;
    std::size_t lost_ = 0;
    std::size_t late_ = 0;
    std::size_t underruns_ = 0;
    std::size_t overflows_ = 0;
};

}  // namespace sip::media
