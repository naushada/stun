#include "media_worker.h"

#include "audio_device.h"
#include "event_loop.h"
#include "g711.h"
#include "jitter_buffer.h"
#include "sip_media.h"

#include "log.h"

#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace sip::media {

namespace {

// Commands sent from the signalling thread to the media thread.
enum Command : uint8_t {
    kStart = 1,
    kStop = 2,
    kShutdown = 3,
};

constexpr std::size_t kFramesPerPacket = 160;  // 20 ms of 8 kHz PCMU
constexpr auto kSendInterval = std::chrono::milliseconds(20);
// Bounds one callback, so a flood cannot starve the command channel.
constexpr int kMaxPacketsPerEvent = 50;
// Send side: captured frames that may wait, and the backlog (after the regular
// packet) at which one extra packet is sent.
constexpr std::size_t kMaxPendingFrames = 8;
constexpr std::size_t kBacklogFrames = 3;
// A tick this long after the previous one is counted as late.
constexpr auto kLateTick = std::chrono::milliseconds(35);
// Receive side: 6 packets = 120 ms, enough for the ~110 ms stalls seen on Wi-Fi.
constexpr std::size_t kJitterFrames = 6;
// Most playout slots caught up in one tick.
constexpr int64_t kMaxSlotsPerTick = 16;

}  // namespace

struct MediaWorker::Impl {
    // Command channel: signalling writes send_fd, the media thread reads recv_fd.
    int cmd_send_fd = -1;
    int cmd_recv_fd = -1;

    // Media/audio configuration (set on the signalling thread before start()).
    std::unique_ptr<MediaSession> session;
    PortRange port_range;
    std::string remote = "(unset)";  // "addr:port", for the stop summary
    std::string mic_device = "null";
    std::string speaker_device = "null";

    // Thread + lifecycle.
    std::thread thread;
    std::atomic<bool> running{false};

    // Stats (media thread writes, signalling thread reads).
    std::atomic<std::size_t> sent{0};
    std::atomic<std::size_t> received{0};
    std::atomic<std::chrono::milliseconds> max_tick_gap{std::chrono::milliseconds(0)};
    std::atomic<std::size_t> late_ticks{0};
    std::atomic<std::size_t> capture_dry{0};
    std::atomic<std::size_t> played{0};
    std::atomic<std::size_t> jb_lost{0};
    std::atomic<std::size_t> jb_late{0};
    std::atomic<std::size_t> jb_underruns{0};
    std::atomic<std::size_t> jb_overflows{0};

    // Owned by the media thread only.
    std::unique_ptr<sip::audio::AudioCapture> capture;
    std::unique_ptr<sip::audio::AudioPlayback> playback;
    int timer_handle = 0;
    std::chrono::steady_clock::time_point started_at;
    int16_t pending[kMaxPendingFrames * kFramesPerPacket];  // captured, not sent
    std::size_t pending_fill = 0;
    bool primed = false;  // the reserve frame has been built up
    bool sending = false;  // at least one packet has gone out
    std::chrono::steady_clock::time_point last_tick;
    std::unique_ptr<JitterBuffer> jitter;
    int64_t slots_played = 0;  // 20 ms playout slots handled since start

    void run() {
        framework::EventLoop loop;
        loop.add_read(cmd_recv_fd, [this, &loop](int) { handle_command(loop); });
        loop.run(false);  // never install process-global signal handlers here
    }

    void handle_command(framework::EventLoop& loop) {
        uint8_t cmd = 0;
        if (::recv(cmd_recv_fd, &cmd, sizeof(cmd), 0) != sizeof(cmd)) return;
        switch (cmd) {
            case kStart: start_loop(loop); break;
            case kStop: stop_loop(loop); break;
            case kShutdown: loop.stop(); break;
            default: break;
        }
    }

    void start_loop(framework::EventLoop& loop) {
        if (running.load() || !session || !session->valid()) return;

        capture = std::make_unique<sip::audio::AudioCapture>(mic_device);
        playback = std::make_unique<sip::audio::AudioPlayback>(speaker_device);
        // The call goes on, but say so: otherwise it is just silent.
        if (!capture->valid())
            SIP_LOG_ERROR("sip", "cannot open microphone '%s': nothing will be sent",
                          mic_device.c_str());
        if (!playback->valid())
            SIP_LOG_ERROR("sip", "cannot open speaker '%s': nothing will be heard",
                          speaker_device.c_str());

        loop.add_read(session->rtp_socket(), [this](int) { on_rtp(); });
        timer_handle = loop.add_timer(kSendInterval, [this] { on_tick(); });
        started_at = std::chrono::steady_clock::now();
        pending_fill = 0;
        primed = false;
        sending = false;
        last_tick = {};
        max_tick_gap.store(std::chrono::milliseconds(0));
        late_ticks.store(0);
        capture_dry.store(0);
        jitter = std::make_unique<JitterBuffer>(kJitterFrames);
        slots_played = 0;
        played.store(0);
        publish_jitter_stats();
        sent.store(0);
        received.store(0);
        running.store(true);
    }

    void stop_loop(framework::EventLoop& loop) {
        if (!running.load()) return;
        running.store(false);
        if (timer_handle != 0) {
            loop.remove_timer(timer_handle);
            timer_handle = 0;
        }
        if (session) loop.remove_read(session->rtp_socket());
        publish_jitter_stats();
        capture.reset();
        playback.reset();

        const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started_at);
        SIP_LOG_NOTICE("sip",
                       "media stopped: local rtp port %d, remote %s, sent=%zu "
                       "received=%zu duration_ms=%lld max_tick_gap_ms=%lld "
                       "late_ticks=%zu capture_dry=%zu played=%zu jb_lost=%zu "
                       "jb_late=%zu jb_underruns=%zu jb_overflows=%zu",
                       session->local_port(), remote.c_str(), sent.load(),
                       received.load(), static_cast<long long>(duration.count()),
                       static_cast<long long>(max_tick_gap.load().count()),
                       late_ticks.load(), capture_dry.load(), played.load(),
                       jb_lost.load(), jb_late.load(), jb_underruns.load(),
                       jb_overflows.load());
    }

    // Capture -> u-law encode -> send, one packet per 20 ms tick. Capture runs
    // on its own clock, so one frame is held in reserve: a tick that comes just
    // before the next frame is complete still has one to send. A second packet
    // goes out only when the backlog grows, so delay cannot build up.
    void on_tick() {
        if (!running.load()) return;
        play_due();
        if (!capture) return;
        note_tick();
        // Non-blocking: never stall the media event loop for an audio frame.
        constexpr std::size_t kCapacity = kMaxPendingFrames * kFramesPerPacket;
        pending_fill += capture->try_read(pending + pending_fill,
                                          kCapacity - pending_fill);
        if (!primed) {
            if (pending_fill < 2 * kFramesPerPacket) {
                if (sending) capture_dry.fetch_add(1);
                return;
            }
            primed = true;
        }
        if (pending_fill < kFramesPerPacket) {
            primed = false;  // ran dry: rebuild the reserve
            capture_dry.fetch_add(1);
            return;
        }
        sending = true;
        send_frame();
        if (pending_fill >= kBacklogFrames * kFramesPerPacket) send_frame();
    }

    void note_tick() {
        const auto now = std::chrono::steady_clock::now();
        if (last_tick != std::chrono::steady_clock::time_point{}) {
            const auto gap =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick);
            if (gap > max_tick_gap.load()) max_tick_gap.store(gap);
            if (gap >= kLateTick) late_ticks.fetch_add(1);
        }
        last_tick = now;
    }

    void send_frame() {
        uint8_t ulaw[kFramesPerPacket];
        sip::audio::linear_to_ulaw(pending, ulaw, kFramesPerPacket);
        pending_fill -= kFramesPerPacket;
        std::memmove(pending, pending + kFramesPerPacket,
                     pending_fill * sizeof(pending[0]));
        if (session->send(ulaw, kFramesPerPacket) > 0) sent.fetch_add(1);
    }

    // Receive -> jitter buffer (driven by RTP socket readability). Takes every
    // waiting packet: packets arrive bunched, and one per event would leave the
    // rest behind.
    void on_rtp() {
        if (!running.load()) return;
        uint8_t ulaw[2048];
        uint16_t seq = 0;
        for (int packets = 0; packets < kMaxPacketsPerEvent; ++packets) {
            const int n = session->try_receive(ulaw, sizeof(ulaw), seq);
            if (n <= 0) return;
            jitter->push(seq, ulaw, static_cast<std::size_t>(n));
            received.fetch_add(1);
        }
    }

    // Jitter buffer -> u-law decode -> play, one slot per 20 ms of elapsed
    // time. Counting time rather than ticks keeps a late timer from leaving a
    // growing backlog.
    void play_due() {
        const auto elapsed = std::chrono::steady_clock::now() - started_at;
        const int64_t due = (elapsed + kSendInterval / 2) / kSendInterval;
        if (due - slots_played > kMaxSlotsPerTick) slots_played = due - kMaxSlotsPerTick;
        std::vector<uint8_t> frame;
        int16_t pcm[2048];
        for (; slots_played < due; ++slots_played) {
            const auto slot = jitter->pop(frame);
            if (slot == JitterBuffer::Slot::kFrame) {
                sip::audio::ulaw_to_linear(frame.data(), pcm, frame.size());
                if (playback) playback->try_write(pcm, frame.size());
                played.fetch_add(1);
            } else if (slot == JitterBuffer::Slot::kLost) {
                std::memset(pcm, 0, kFramesPerPacket * sizeof(pcm[0]));
                if (playback) playback->try_write(pcm, kFramesPerPacket);
            }
        }
        publish_jitter_stats();
    }

    void publish_jitter_stats() {
        jb_lost.store(jitter->lost());
        jb_late.store(jitter->late());
        jb_underruns.store(jitter->underruns());
        jb_overflows.store(jitter->overflows());
    }
};

MediaWorker::MediaWorker() : impl_(std::make_unique<Impl>()) {
    int fds[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) != 0) {
        SIP_LOG_ERROR("sip", "MediaWorker: socketpair failed");
        return;
    }
    impl_->cmd_send_fd = fds[0];
    impl_->cmd_recv_fd = fds[1];
    impl_->thread = std::thread([this] { impl_->run(); });
}

MediaWorker::~MediaWorker() {
    if (impl_->cmd_send_fd >= 0) {
        const uint8_t cmd = kShutdown;
        ::send(impl_->cmd_send_fd, &cmd, 1, 0);
    }
    if (impl_->thread.joinable()) impl_->thread.join();
    if (impl_->cmd_send_fd >= 0) ::close(impl_->cmd_send_fd);
    if (impl_->cmd_recv_fd >= 0) ::close(impl_->cmd_recv_fd);
}

bool MediaWorker::valid() const {
    return impl_->cmd_send_fd >= 0 && impl_->cmd_recv_fd >= 0 &&
           impl_->thread.joinable();
}

void MediaWorker::set_audio(const std::string& mic_device,
                            const std::string& speaker_device) {
    impl_->mic_device = mic_device;
    impl_->speaker_device = speaker_device;
}

void MediaWorker::set_port_range(PortRange range) {
    impl_->port_range = range;
}

bool MediaWorker::set_media(int local_port, const std::string& remote_addr,
                            int remote_port) {
    impl_->session = std::make_unique<MediaSession>(local_port, impl_->port_range);
    if (!impl_->session->valid()) return false;
    if (!remote_addr.empty() && remote_port > 0) set_remote(remote_addr, remote_port);
    return true;
}

void MediaWorker::set_remote(const std::string& remote_addr, int remote_port) {
    if (!impl_->session) return;
    impl_->session->set_remote(remote_addr, remote_port);
    impl_->remote = remote_addr + ":" + std::to_string(remote_port);
}

int MediaWorker::local_port() const {
    return impl_->session ? impl_->session->local_port() : -1;
}

int MediaWorker::rtp_socket() const {
    return impl_->session ? impl_->session->rtp_socket() : -1;
}

bool MediaWorker::start() {
    if (!valid()) return false;
    if (!impl_->session || !impl_->session->valid()) return false;
    if (impl_->running.load()) return true;
    const uint8_t cmd = kStart;
    ::send(impl_->cmd_send_fd, &cmd, 1, 0);
    return true;
}

void MediaWorker::stop() {
    // Always send: an async start may still be queued, and the media thread
    // will process Start then Stop in order.
    if (!valid()) return;
    const uint8_t cmd = kStop;
    ::send(impl_->cmd_send_fd, &cmd, 1, 0);
}

bool MediaWorker::running() const {
    return impl_->running.load();
}

std::size_t MediaWorker::packets_sent() const {
    return impl_->sent.load();
}

std::size_t MediaWorker::packets_received() const {
    return impl_->received.load();
}

std::chrono::milliseconds MediaWorker::max_tick_gap() const {
    return impl_->max_tick_gap.load();
}

std::size_t MediaWorker::late_ticks() const {
    return impl_->late_ticks.load();
}

std::size_t MediaWorker::capture_dry() const {
    return impl_->capture_dry.load();
}

std::size_t MediaWorker::frames_played() const {
    return impl_->played.load();
}

std::size_t MediaWorker::frames_lost() const {
    return impl_->jb_lost.load();
}

std::size_t MediaWorker::playout_underruns() const {
    return impl_->jb_underruns.load();
}

}  // namespace sip::media
