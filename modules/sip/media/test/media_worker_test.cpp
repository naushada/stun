#include "media_worker.h"
#include "sip_media.h"
#include "tone_check.h"
#include "wav.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <thread>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

// Loopback: the worker's media thread sends RTP to a peer session and receives
// RTP back, driven by start/stop commands from the test (signalling) thread.
void test_media_worker_loopback() {
    // Both sessions bind ephemeral ports: no fixed-port collisions in CI.
    sip::media::MediaSession peer(0);
    CHECK(peer.valid());

    sip::media::MediaWorker worker;
    CHECK(worker.valid());
    worker.set_audio("null", "null");
    CHECK(worker.set_media(0, "127.0.0.1", peer.local_port()));
    peer.set_remote("127.0.0.1", worker.local_port());

    CHECK(worker.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    // The worker's 20 ms timer should have sent RTP packets to the peer.
    CHECK(worker.running());
    CHECK(worker.packets_sent() > 0);

    uint8_t buf[2048];
    CHECK(peer.try_receive(buf, sizeof(buf)) > 0);

    // Send some packets back from the peer; the worker should receive them.
    const uint8_t payload[4] = {0xde, 0xad, 0xbe, 0xef};
    for (int i = 0; i < 5; ++i) peer.send(payload, sizeof(payload));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(worker.packets_received() > 0);

    // Stop the loop on demand; the media thread goes idle.
    worker.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!worker.running());
}

// One second of media between two workers is ~50 packets each way (one per
// 20 ms); anything far from that means packets are being lost or split.
void test_media_worker_packet_rate() {
    sip::media::MediaWorker a;
    sip::media::MediaWorker b;
    a.set_audio("null", "null");
    b.set_audio("null", "null");
    CHECK(a.set_media(0, "", 0));
    CHECK(b.set_media(0, "", 0));
    a.set_remote("127.0.0.1", b.local_port());
    b.set_remote("127.0.0.1", a.local_port());

    CHECK(a.start());
    CHECK(b.start());
    std::this_thread::sleep_for(std::chrono::seconds(1));
    a.stop();
    b.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::printf("a sent=%zu received=%zu, b sent=%zu received=%zu\n", a.packets_sent(),
                a.packets_received(), b.packets_sent(), b.packets_received());
    for (const auto* w : {&a, &b}) {
        CHECK(w->packets_sent() >= 40 && w->packets_sent() <= 60);
        CHECK(w->packets_received() >= 40 && w->packets_received() <= 60);
    }
}

// Networks deliver packets bunched together; every one must still be counted.
void test_media_worker_counts_bursts() {
    sip::media::MediaSession peer(0);
    sip::media::MediaWorker worker;
    worker.set_audio("null", "null");
    CHECK(worker.set_media(0, "127.0.0.1", peer.local_port()));
    peer.set_remote("127.0.0.1", worker.local_port());
    CHECK(worker.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    const uint8_t frame[160] = {0};
    constexpr int kBursts = 20;
    constexpr int kPerBurst = 5;  // 100 ms of audio at once
    for (int b = 0; b < kBursts; ++b) {
        for (int i = 0; i < kPerBurst; ++i) peer.send(frame, sizeof(frame));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(400));  // drain
    worker.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::printf("burst: sent=%d received=%zu\n", kBursts * kPerBurst,
                worker.packets_received());
    CHECK(worker.packets_received() == kBursts * kPerBurst);
    // 100 ms clumps are within the jitter buffer: every frame plays in order.
    std::printf("playout: played=%zu lost=%zu underruns=%zu\n", worker.frames_played(),
                worker.frames_lost(), worker.playout_underruns());
    CHECK(worker.frames_played() == kBursts * kPerBurst);
    CHECK(worker.frames_lost() == 0);
    CHECK(worker.playout_underruns() <= 1);  // the end of the stream
}

// 5 s of audio is 250 packets of 160 samples, one every 20 ms: no short frames,
// no back-to-back pairs and no skipped ticks (a few allowed for scheduling).
void test_media_worker_send_pacing() {
    sip::media::MediaSession peer(0);
    sip::media::MediaWorker worker;
    worker.set_audio("null", "null");
    CHECK(worker.set_media(0, "127.0.0.1", peer.local_port()));

    std::size_t got = 0;
    std::size_t short_frames = 0;
    uint8_t buf[2048];
    std::size_t bunched = 0;  // under 5 ms after the previous packet
    std::size_t late = 0;     // 35 ms or more after it
    auto last = std::chrono::steady_clock::now();
    CHECK(worker.start());
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < end) {
        const int n = peer.try_receive(buf, sizeof(buf));
        if (n > 0) {
            const auto now = std::chrono::steady_clock::now();
            const auto gap = now - last;
            if (got && gap < std::chrono::milliseconds(5)) ++bunched;
            if (got && gap >= std::chrono::milliseconds(35)) ++late;
            last = now;
            ++got;
            if (n != 160) ++short_frames;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    worker.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::printf("pacing: sent=%zu peer_got=%zu short=%zu\n", worker.packets_sent(), got,
                short_frames);
    CHECK(worker.packets_sent() >= 245 && worker.packets_sent() <= 255);
    CHECK(short_frames == 0);
    std::printf("spacing: bunched=%zu late=%zu\n", bunched, late);
    CHECK(bunched <= 2);
    CHECK(late <= 2);

    // The same health figures the "media stopped" log line reports.
    std::printf("health: max_tick_gap_ms=%lld late_ticks=%zu capture_dry=%zu\n",
                static_cast<long long>(worker.max_tick_gap().count()), worker.late_ticks(),
                worker.capture_dry());
    CHECK(worker.max_tick_gap() >= std::chrono::milliseconds(19));
    CHECK(worker.max_tick_gap() < std::chrono::milliseconds(200));
    CHECK(worker.late_ticks() <= 2);
    CHECK(worker.capture_dry() <= 3);
}

// A tone sent by one worker must come out of the other's speaker, unbroken.
void test_media_worker_tone_end_to_end() {
    const std::string path = "/tmp/media_worker_tone.wav";
    std::remove(path.c_str());
    {
        sip::media::MediaWorker talker, listener;
        talker.set_audio("tone", "null");
        listener.set_audio("null", "wav:" + path);
        CHECK(talker.set_media(0, "", 0));
        CHECK(listener.set_media(0, "", 0));
        talker.set_remote("127.0.0.1", listener.local_port());
        listener.set_remote("127.0.0.1", talker.local_port());
        CHECK(listener.start());
        CHECK(talker.start());
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
        talker.stop();
        listener.stop();
    }  // joins the media threads, so the recording is complete

    std::vector<int16_t> heard;
    CHECK(sip::audio::read_wav(path, heard));
    // 20 ms windows: all but the first and last must carry the tone.
    std::size_t windows = heard.size() / 160, bad = 0;
    for (std::size_t w = 1; w + 1 < windows; ++w)
        if (sip::audio::test::tone_ratio(heard, w * 160, 160) < 0.9) ++bad;
    std::printf("tone: heard_ms=%zu bad_windows=%zu\n", heard.size() / 8, bad);
    CHECK(heard.size() >= 8000 * 3 / 2);  // 2 s less the 120 ms buffer and start-up
    CHECK(bad == 0);
}

}  // namespace

int main() {
    test_media_worker_loopback();
    test_media_worker_packet_rate();
    test_media_worker_counts_bursts();
    test_media_worker_send_pacing();
    test_media_worker_tone_end_to_end();

    if (failures == 0) {
        std::printf("All media worker tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
