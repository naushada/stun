// sip_client.h — minimal SIP user-agent client (REGISTER) over Sofia-SIP nua.

#pragma once

#include <chrono>
#include <memory>
#include <string>

namespace sip::client {

struct Config {
    std::string from;       // e.g. "sip:alice@example.com"
    std::string registrar;  // e.g. "sip:example.com"
    std::string username;   // digest auth user; empty = do not answer challenges
    std::string password;   // digest auth password (never logged)
    std::string contact;    // optional; empty = let Sofia-SIP choose (rport NATify)
    std::string local_url;  // explicit local URL; empty = derive from local_interface/registrar
    std::string local_interface; // optional interface to bind (overrides auto-detect)
    int local_port = 5090;   // local bind port when the host is derived (not local_url)
    std::string media_addr; // SDP connection address for local media; empty = "127.0.0.1"
    std::string stun_server; // STUN server "host:port" for media reflexive addr; empty = none
    bool stun_enabled = false; // query the media reflexive address via STUN
    std::string audio_device; // capture/playback device; "null" = silence/discard
    std::string mic_device;     // overrides audio_device, e.g. "tone"
    std::string speaker_device; // overrides audio_device, e.g. "wav:/path.wav"
    std::chrono::milliseconds call_duration{10000}; // call(): hold time before BYE
    int rtp_port_min = 30000; // RTP/RTCP port range (keep inside the firewall's)
    int rtp_port_max = 40000;
    int register_refresh_ms = 3600000; // re-REGISTER interval in milliseconds
    // Control mode, after a failed REGISTER: first wait, doubled up to the
    // maximum. 401/403/407 wait the maximum at once.
    int register_retry_ms = 5000;
    int register_retry_max_ms = 300000;
    // Control mode: a call that has had no audio from the peer for this long is
    // ended (BYE, then ENDED "no audio from peer"). It covers a hang-up (BYE) that
    // never arrived. 0 = never.
    std::chrono::milliseconds media_timeout{30000};
    // Control mode: an incoming call that is not answered (ANSWER, DECLINE) within this
    // time is refused with 480 and reported as ENDED not answered.
    std::chrono::milliseconds ring_timeout{30000};
    // Control mode: answer an incoming call at once, for a device with no screen.
    bool auto_answer = false;
    // Control mode: where ACCOUNT saves the login. A saved one replaces
    // username/password and the user in from/registrar. Empty = no ACCOUNT.
    std::string account_file;
    // The caller's name in the From header of a call (call and control modes), for an
    // account set by hand. An enrolled device's own name takes its place. Empty = plain From.
    std::string display_name;
    // A resolv.conf-style file for the DNS servers. Empty = the system's /etc/resolv.conf.
    // Needed where that file does not exist (an iOS app writes its own).
    std::string resolv_conf;
    bool log_hex = false; // add each SIP message's exact bytes to the debug log
};

struct SipClientImpl;  // opaque

class SipClient {
public:
    explicit SipClient(Config config);
    ~SipClient();
    SipClient(const SipClient&) = delete;
    SipClient& operator=(const SipClient&) = delete;

    bool valid() const;

    // Send REGISTER and run the event loop until a response arrives.
    // Returns true on a 2xx response.
    bool run();

    // Phase 3: send a MESSAGE with a text/plain body.
    bool message(const std::string& to, const std::string& body);

    // Phase 4: place a call with media. Builds an SDP offer from a local oRTP
    // session, sends it in the INVITE, parses the 200 OK's SDP answer to set the
    // remote RTP endpoint, then sends BYE. Returns true if the full lifecycle
    // completes with 2xx responses.
    bool call(const std::string& to);

    // Phase 4 (UAS): wait for an incoming INVITE, answer it (200 OK + SDP
    // answer), and run until the call is torn down (BYE). `timeout` bounds the
    // initial wait for the INVITE (zero = wait forever). Returns true if a call
    // was answered and then released by BYE.
    bool answer(std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

    // Phase 4 (serve): REGISTER (publish the Contact), then run the event loop
    // indefinitely, auto-answering incoming calls with media. Runs until the
    // process is stopped. Returns false if setup fails.
    bool serve();

    // Control mode (softphone/SPEC.md): REGISTER, then take commands from
    // `in_fd` and report events on `out_fd`, one line each. Ends on QUIT, end of
    // file on `in_fd`, or `stop_fd` becoming readable (-1 = none), hanging up
    // any call first. Incoming calls are refused. Returns false if setup fails
    // or an event cannot be written. Ignores SIGPIPE for the whole process.
    bool control(int in_fd, int out_fd, int stop_fd = -1);

private:
    bool invite(const std::string& to, const std::string& offer);
    bool bye();
    bool run_until(int expected_event);
    bool wait_for(bool& flag, std::chrono::milliseconds timeout);

    std::unique_ptr<SipClientImpl> impl_;
};

}  // namespace sip::client
