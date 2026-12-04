// sip_media.h — a small RTP/RTCP media session over oRTP.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace sip::media {

// Ports to pick from when no explicit local port is given. RTP takes an even
// port and RTCP the next one (RFC 3550 §11).
struct PortRange {
    int min = 30000;
    int max = 40000;
};

class MediaSession {
public:
    // Create a send/receive RTP session bound to `local_port`; 0 picks a free
    // RTP/RTCP pair from `range`. Replies go to the address packets actually
    // come from (symmetric RTP), which may differ from set_remote().
    explicit MediaSession(int local_port, PortRange range = {});
    ~MediaSession();
    MediaSession(const MediaSession&) = delete;
    MediaSession& operator=(const MediaSession&) = delete;

    bool valid() const;
    int local_port() const;

    // The bound RTCP port, or -1 if invalid.
    int rtcp_port() const;

    // The underlying RTP socket descriptor (for running STUN on this very
    // socket, since the NAT mapping is per-socket). -1 if invalid.
    int rtp_socket() const;

    // Set the remote peer (RTP address + port) from the SDP answer.
    void set_remote(const std::string& address, int port);

    // Send an RTP payload. Returns bytes sent, or -1 on error.
    int send(const uint8_t* data, size_t len);

    // Receive an RTP payload (blocking). Returns bytes received, or -1.
    int receive(uint8_t* data, size_t max_len);

    // Receive an RTP payload without waiting. Returns bytes received, 0 if no
    // packet was available, or -1 on error. Use this from an event-loop callback
    // so a missing packet never blocks the loop.
    int try_receive(uint8_t* data, size_t max_len);

    // The same, also giving the packet's RTP sequence number.
    int try_receive(uint8_t* data, size_t max_len, uint16_t& seq);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sip::media
