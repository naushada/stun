#include "sip_media.h"

#include <ortp/ortp.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace sip::media {

namespace {

// oRTP's runtime is process-global: ortp_init()/ortp_exit() must happen once
// for the whole process, not per session. Reference-count so the last live
// MediaSession tears the runtime down after every session has been destroyed.
std::atomic<int> g_ortp_refs{0};

void ortp_acquire() {
    if (g_ortp_refs.fetch_add(1, std::memory_order_acq_rel) == 0) {
        ortp_init();
    }
}

void ortp_release() {
    if (g_ortp_refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        ortp_exit();
    }
}

}  // namespace

struct MediaSession::Impl {
    RtpSession* session = nullptr;
    int local_port = -1;
    uint32_t send_ts = 0;
    uint32_t recv_ts = 0;
};

MediaSession::MediaSession(int local_port) : impl_(std::make_unique<Impl>()) {
    ortp_acquire();
    impl_->session = rtp_session_new(RTP_SESSION_SENDRECV);
    if (!impl_->session) return;  // destructor releases the one reference

    // Manual mode: no oRTP scheduler thread. Receive is non-blocking and the
    // wrapper below adds a bounded poll so it reads as a blocking call.
    rtp_session_set_scheduling_mode(impl_->session, 0);
    rtp_session_set_blocking_mode(impl_->session, 0);
    // oRTP 4.x enables its jitter buffer by default, which holds packets back
    // until the buffer's nominal delay elapses. Deliver packets immediately.
    rtp_session_enable_jitter_buffer(impl_->session, 0);
    rtp_session_set_payload_type(impl_->session, 0);  // PCMU

    rtp_session_set_local_addr(impl_->session, "0.0.0.0", local_port, -1);
    impl_->local_port = rtp_session_get_local_port(impl_->session);
}

MediaSession::~MediaSession() {
    if (impl_->session) {
        rtp_session_destroy(impl_->session);
        impl_->session = nullptr;
    }
    ortp_release();
}

bool MediaSession::valid() const {
    return impl_->session != nullptr && impl_->local_port >= 0;
}

int MediaSession::local_port() const {
    return impl_->local_port;
}

int MediaSession::rtp_socket() const {
    if (!impl_->session) return -1;
    return static_cast<int>(rtp_session_get_rtp_socket(impl_->session));
}

void MediaSession::set_remote(const std::string& address, int port) {
    if (impl_->session)
        rtp_session_set_remote_addr(impl_->session, address.c_str(), port);
}

int MediaSession::send(const uint8_t* data, size_t len) {
    if (!impl_->session) return -1;
    int n = rtp_session_send_with_ts(impl_->session, data, static_cast<int>(len),
                                     impl_->send_ts);
    impl_->send_ts += 160;  // nominal 20 ms of PCMU samples
    return n;
}

int MediaSession::receive(uint8_t* data, size_t max_len) {
    if (!impl_->session) return -1;

    // Non-blocking receive with a bounded wait, so the caller gets blocking-like
    // semantics without oRTP's scheduler thread. oRTP dereferences have_more
    // unconditionally, and skips the socket read if the same user timestamp is
    // passed twice in a row, so hand it a fresh monotonic timestamp each try.
    constexpr auto kPollInterval = std::chrono::milliseconds(1);
    constexpr int kMaxAttempts = 500;  // ~500 ms total
    int have_more = 0;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        int n = rtp_session_recv_with_ts(impl_->session, data,
                                         static_cast<int>(max_len), impl_->recv_ts++,
                                         &have_more);
        if (n > 0) return n;
        std::this_thread::sleep_for(kPollInterval);
    }
    return 0;
}

int MediaSession::try_receive(uint8_t* data, size_t max_len) {
    if (!impl_->session) return -1;
    int have_more = 0;
    int n = rtp_session_recv_with_ts(impl_->session, data, static_cast<int>(max_len),
                                     impl_->recv_ts++, &have_more);
    return n > 0 ? n : 0;
}

}  // namespace sip::media
