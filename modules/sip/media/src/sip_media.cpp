#include "sip_media.h"

#include "log.h"

#include <ortp/ortp.h>

#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <thread>

namespace sip::media {

namespace {

// oRTP logs through bctoolbox, outside our logging engine. Forward them as
// JSON records under module "rtp", so log_level = { rtp = "debug" } controls
// them exactly like the SIP/STUN modules.
logging::Level map_ortp_level(int lev) {
    switch (lev) {
    case ORTP_FATAL: return logging::Level::Critical;
    case ORTP_ERROR: return logging::Level::Error;
    case ORTP_WARNING: return logging::Level::Warning;
    case ORTP_MESSAGE: return logging::Level::Notice;
    case ORTP_TRACE: return logging::Level::Info;
    default: return logging::Level::Debug;
    }
}

void ortp_log_bridge(const char* domain, OrtpLogLevel lev, const char* fmt,
                     va_list args) {
    const logging::Level level = map_ortp_level(lev);
    if (!logging::enabled(level, "rtp")) return;

    char buf[1024];
    va_list copy;
    va_copy(copy, args);
    std::vsnprintf(buf, sizeof buf, fmt, copy);
    va_end(copy);

    // bctbx appends a newline; the JSON logger is line-oriented.
    size_t len = std::strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';

    logging::log(level, "rtp", "[%s] %s", domain ? domain : "ortp", buf);
}

void install_ortp_log_bridge() {
    ortp_set_log_handler(ortp_log_bridge);
    ortp_set_log_level_mask(nullptr, ORTP_DEBUG | ORTP_TRACE | ORTP_MESSAGE |
                                        ORTP_WARNING | ORTP_ERROR | ORTP_FATAL);
}

// oRTP's runtime is process-global: ortp_init()/ortp_exit() must happen once
// for the whole process, not per session. Reference-count so the last live
// MediaSession tears the runtime down after every session has been destroyed.
std::atomic<int> g_ortp_refs{0};

void ortp_acquire() {
    if (g_ortp_refs.fetch_add(1, std::memory_order_acq_rel) == 0) {
        ortp_init();
        install_ortp_log_bridge();
    }
}

void ortp_release() {
    if (g_ortp_refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        ortp_exit();
    }
}

// A fresh session configured for this client, not yet bound.
RtpSession* new_session() {
    RtpSession* session = rtp_session_new(RTP_SESSION_SENDRECV);
    if (!session) return nullptr;
    // Manual mode: no oRTP scheduler thread. Receive is non-blocking and the
    // wrapper below adds a bounded poll so it reads as a blocking call.
    rtp_session_set_scheduling_mode(session, 0);
    rtp_session_set_blocking_mode(session, 0);
    // oRTP 4.x enables its jitter buffer by default, which holds packets back
    // until the buffer's nominal delay elapses. Deliver packets immediately.
    rtp_session_enable_jitter_buffer(session, 0);
    rtp_session_set_payload_type(session, 0);  // PCMU
    // Reply to where packets come from: a NAT may map us a different port than
    // the one the peer learned over STUN and put in its SDP.
    rtp_session_set_symmetric_rtp(session, 1);
    // With address reuse, a second session could silently share a port.
    rtp_session_set_reuseaddr(session, 0);
    return session;
}

// Bind to `rtp_port`/`rtcp_port` (rtcp -1 = any). Returns nullptr when taken.
RtpSession* bind_session(int rtp_port, int rtcp_port) {
    RtpSession* session = new_session();
    if (session &&
        rtp_session_set_local_addr(session, "0.0.0.0", rtp_port, rtcp_port) != 0) {
        rtp_session_destroy(session);
        session = nullptr;
    }
    return session;
}

// First free even/odd pair in `range`, starting at a random point so that
// consecutive calls do not reuse the previous call's ports.
RtpSession* bind_pair(PortRange range) {
    const int first = range.min + (range.min % 2);
    const int pairs = (range.max - first + 1) / 2;
    if (first <= 0 || range.max > 65535 || pairs <= 0) return nullptr;
    std::random_device random;
    const int start = static_cast<int>(random() % static_cast<unsigned>(pairs));
    for (int i = 0; i < pairs; ++i) {
        const int port = first + 2 * ((start + i) % pairs);
        if (RtpSession* session = bind_session(port, port + 1)) return session;
    }
    return nullptr;
}

// Take the next RTP packet and copy its payload; 0 when none is waiting. This
// is the packet API on purpose: rtp_session_recv_with_ts() reads by timestamp
// range, which lost 80 of 100 packets that arrived in bunches.
int next_payload(RtpSession* session, uint32_t user_ts, uint8_t* data, size_t max_len,
                 uint16_t* seq = nullptr) {
    mblk_t* packet = rtp_session_recvm_with_ts(session, user_ts);
    if (!packet) return 0;
    if (seq) *seq = rtp_get_seqnumber(packet);
    unsigned char* payload = nullptr;
    int n = rtp_get_payload(packet, &payload);
    if (n > static_cast<int>(max_len)) n = static_cast<int>(max_len);
    if (n > 0) std::memcpy(data, payload, static_cast<size_t>(n));
    freemsg(packet);
    return n > 0 ? n : 0;
}

}  // namespace

struct MediaSession::Impl {
    RtpSession* session = nullptr;
    int local_port = -1;
    uint32_t send_ts = 0;
    uint32_t recv_ts = 0;
};

MediaSession::MediaSession(int local_port, PortRange range)
    : impl_(std::make_unique<Impl>()) {
    ortp_acquire();
    impl_->session = local_port > 0 ? bind_session(local_port, -1) : bind_pair(range);
    if (!impl_->session) {  // destructor releases the one reference
        SIP_LOG_ERROR("rtp", "no free RTP port (requested %d, range %d-%d)", local_port,
                      range.min, range.max);
        return;
    }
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

int MediaSession::rtcp_port() const {
    if (!impl_->session) return -1;
    sockaddr_storage addr{};
    socklen_t len = sizeof(addr);
    const int fd = static_cast<int>(rtp_session_get_rtcp_socket(impl_->session));
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return -1;
    if (addr.ss_family == AF_INET6)
        return ntohs(reinterpret_cast<const sockaddr_in6*>(&addr)->sin6_port);
    return ntohs(reinterpret_cast<const sockaddr_in*>(&addr)->sin_port);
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
    // semantics without oRTP's scheduler thread. oRTP skips the socket read if
    // the same user timestamp is passed twice, so hand it a fresh one each try.
    constexpr auto kPollInterval = std::chrono::milliseconds(1);
    constexpr int kMaxAttempts = 500;  // ~500 ms total
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        const int n = next_payload(impl_->session, impl_->recv_ts++, data, max_len);
        if (n > 0) return n;
        std::this_thread::sleep_for(kPollInterval);
    }
    return 0;
}

int MediaSession::try_receive(uint8_t* data, size_t max_len) {
    if (!impl_->session) return -1;
    return next_payload(impl_->session, impl_->recv_ts++, data, max_len);
}

int MediaSession::try_receive(uint8_t* data, size_t max_len, uint16_t& seq) {
    if (!impl_->session) return -1;
    return next_payload(impl_->session, impl_->recv_ts++, data, max_len, &seq);
}

}  // namespace sip::media
