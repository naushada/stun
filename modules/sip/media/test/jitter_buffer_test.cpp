// jitter_buffer_test.cpp — deterministic: no sockets, threads or clocks. One
// pop() is one 20 ms playout slot.
#include "jitter_buffer.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

int g_failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

using sip::media::JitterBuffer;

void push(JitterBuffer& jb, uint16_t seq) {
    const uint8_t payload[2] = {static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq)};
    jb.push(seq, payload, sizeof(payload));
}

// The sequence number played in this slot, or -1 for none.
int pop(JitterBuffer& jb) {
    std::vector<uint8_t> frame;
    if (jb.pop(frame) != JitterBuffer::Slot::kFrame || frame.size() != 2) return -1;
    return (frame[0] << 8) | frame[1];
}

void test_holds_the_delay_before_playing() {
    JitterBuffer jb(3);
    std::vector<uint8_t> frame;
    push(jb, 10);
    push(jb, 11);
    CHECK(jb.pop(frame) == JitterBuffer::Slot::kWaiting);
    push(jb, 12);
    CHECK(pop(jb) == 10);
    CHECK(pop(jb) == 11);
    CHECK(pop(jb) == 12);
}

void test_reorders_and_drops_duplicates() {
    JitterBuffer jb(3);
    push(jb, 2);
    push(jb, 1);
    push(jb, 2);
    push(jb, 3);
    CHECK(pop(jb) == 1);
    CHECK(pop(jb) == 2);
    CHECK(pop(jb) == 3);
    CHECK(jb.depth() == 0);
}

void test_missing_packet_costs_one_slot_and_late_arrival_is_dropped() {
    JitterBuffer jb(3);
    std::vector<uint8_t> frame;
    push(jb, 1);
    push(jb, 3);
    push(jb, 4);
    CHECK(pop(jb) == 1);
    CHECK(jb.pop(frame) == JitterBuffer::Slot::kLost);
    push(jb, 2);  // its slot has gone
    CHECK(pop(jb) == 3);
    CHECK(pop(jb) == 4);
    CHECK(jb.lost() == 1);
    CHECK(jb.late() == 1);
}

// A 120 ms stall followed by the clumped packets must not be audible.
void test_rides_out_a_stall() {
    JitterBuffer jb(6);
    uint16_t next = 0;
    int played = 0;
    for (int i = 0; i < 6; ++i) push(jb, next++);
    for (int round = 0; round < 10; ++round) {
        for (int slot = 0; slot < 20; ++slot) {  // steady
            push(jb, next++);
            if (pop(jb) == played) ++played;
        }
        for (int slot = 0; slot < 5; ++slot)  // stall: nothing arrives
            if (pop(jb) == played) ++played;
        for (int i = 0; i < 5; ++i) push(jb, next++);  // the clump
    }
    CHECK(played == 250);
    CHECK(jb.underruns() == 0);
    CHECK(jb.lost() == 0);
}

void test_underrun_rebuilds_the_delay() {
    JitterBuffer jb(3);
    std::vector<uint8_t> frame;
    for (uint16_t s = 1; s <= 3; ++s) push(jb, s);
    for (int s = 1; s <= 3; ++s) CHECK(pop(jb) == s);
    CHECK(jb.pop(frame) == JitterBuffer::Slot::kWaiting);
    CHECK(jb.pop(frame) == JitterBuffer::Slot::kWaiting);
    CHECK(jb.underruns() == 1);  // one gap, however long
    push(jb, 4);
    CHECK(jb.pop(frame) == JitterBuffer::Slot::kWaiting);
    push(jb, 5);
    push(jb, 6);
    CHECK(pop(jb) == 4);
    CHECK(jb.lost() == 0);
}

// Delay must not grow without bound when packets outrun playout.
void test_overflow_drops_the_oldest() {
    JitterBuffer jb(3);  // holds at most 2 * 3 + 4 = 10
    for (uint16_t s = 1; s <= 15; ++s) push(jb, s);
    CHECK(jb.depth() == 10);
    CHECK(jb.overflows() == 5);
    CHECK(pop(jb) == 6);
}

void test_sequence_number_wraps() {
    JitterBuffer jb(3);
    push(jb, 65534);
    push(jb, 0);
    push(jb, 65535);
    CHECK(pop(jb) == 65534);
    CHECK(pop(jb) == 65535);
    CHECK(pop(jb) == 0);
    CHECK(jb.lost() == 0);
}

// A sender that restarts its numbering must not be discarded as "late".
void test_large_jump_resyncs() {
    JitterBuffer jb(3);
    for (uint16_t s = 5000; s < 5003; ++s) push(jb, s);
    for (int s = 5000; s < 5003; ++s) CHECK(pop(jb) == s);
    for (uint16_t s = 10; s < 13; ++s) push(jb, s);
    CHECK(pop(jb) == 10);
}

}  // namespace

int main() {
    test_holds_the_delay_before_playing();
    test_reorders_and_drops_duplicates();
    test_missing_packet_costs_one_slot_and_late_arrival_is_dropped();
    test_rides_out_a_stall();
    test_underrun_rebuilds_the_delay();
    test_overflow_drops_the_oldest();
    test_sequence_number_wraps();
    test_large_jump_resyncs();
    if (g_failures == 0) std::printf("jitter buffer tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
