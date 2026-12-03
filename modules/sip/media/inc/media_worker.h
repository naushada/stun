// media_worker.h — Active Object that runs the RTP media loop on its own thread.
//
// The Sofia-SIP signalling thread drives it through start()/stop(), delivered to
// the media thread over a socketpair command channel. The media thread watches
// both the RTP socket and the command channel on one libevent loop, so a blocked
// media operation can never stall signalling.

#pragma once

#include "sip_media.h"

#include <cstddef>
#include <memory>
#include <string>

namespace sip::media {

class MediaWorker {
public:
    MediaWorker();
    ~MediaWorker();
    MediaWorker(const MediaWorker&) = delete;
    MediaWorker& operator=(const MediaWorker&) = delete;

    bool valid() const;

    // Configure the audio endpoints (before start). "null" = silence/discard
    // (headless tests); otherwise an audio device name.
    void set_audio(const std::string& mic_device, const std::string& speaker_device);

    // Ports set_media(0, …) picks from. Call before set_media().
    void set_port_range(PortRange range);

    // Bind the RTP session to `local_port` and (when non-empty) set the remote
    // endpoint. Call on the signalling thread before start().
    bool set_media(int local_port, const std::string& remote_addr, int remote_port);

    // Point the RTP session at the peer, e.g. after SDP negotiation. Call on
    // the signalling thread before start().
    void set_remote(const std::string& remote_addr, int remote_port);

    // The bound RTP port (for the SDP answer). Valid after set_media(); -1 if
    // no media has been set.
    int local_port() const;

    // The underlying RTP socket (for STUN on the media path). -1 if unset.
    int rtp_socket() const;

    // Start/stop the media loop. Asynchronous: the media thread reacts to the
    // command. start() returns false if the worker can't run (no media set).
    bool start();
    void stop();

    bool running() const;

    // Packets sent/received (for tests and diagnostics).
    std::size_t packets_sent() const;
    std::size_t packets_received() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sip::media
