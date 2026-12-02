#include "media_worker.h"
#include "sip_media.h"

#include <chrono>
#include <cstdio>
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

}  // namespace

int main() {
    test_media_worker_loopback();

    if (failures == 0) {
        std::printf("All media worker tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
