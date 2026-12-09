// sip_client_impl.h — internals shared by sip_client.cpp and control_mode.cpp.

#pragma once

#include "media_worker.h"
#include "sip_client.h"

#include "crypto.h"
#include "log.h"

#include <sofia-sip/nua.h>
#include <sofia-sip/sip.h>
#include <sofia-sip/su_alloc.h>
#include <sofia-sip/su_wait.h>
#include <sofia-sip/url.h>

#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>

namespace sip::client {

// "Not waiting for a response". Cannot be 0: that is nua_i_error.
constexpr int kNoEvent = -1;

// Defined in sip_client.cpp.
void log_message(const char* direction, const std::string& message, bool log_hex);

// Reads the messages Sofia's transport dumps to a private temporary file: the
// only view of what actually goes on the wire, including our own requests.
struct WireTrace {
    std::string path;  // empty = not tracing
    bool log_hex = false;
    std::streamoff consumed = 0;  // bytes of the file already logged

    void open(bool hex) {
        log_hex = hex;
        char name[] = "/tmp/sip_trace_XXXXXX";  // created readable by us only
        const int fd = ::mkstemp(name);
        if (fd < 0) return;
        ::close(fd);
        path = name;
    }

    // Log every message dumped since the last call. Each is a line
    // "sent|recv N bytes ...:", the message, then a "\v\n" separator. For a
    // sent message Sofia writes only the headers, though N counts the body too,
    // so the separator, not N, marks the end.
    void drain() {
        if (path.empty()) return;
        std::ifstream in(path, std::ios::binary);
        in.seekg(consumed);
        const std::string data((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        if (data.empty()) return;
        std::size_t pos = 0;
        std::size_t done = 0;  // end of the last complete line or message
        while (pos < data.size()) {
            std::size_t eol = data.find('\n', pos);
            if (eol == std::string::npos) break;
            const std::string head = data.substr(pos, eol - pos);
            pos = eol + 1;
            const bool send = head.rfind("sent ", 0) == 0;
            if (!send && head.rfind("recv ", 0) != 0) {
                done = pos;
                continue;
            }
            const std::size_t len = std::strtoul(head.c_str() + 5, nullptr, 10);
            std::size_t end = pos + len;
            if (end + 2 > data.size() || data.compare(end, 2, "\v\n") != 0)
                end = data.find("\v\n", pos);
            if (end == std::string::npos) break;  // still being written
            std::string message = data.substr(pos, end - pos);
            if (send && message.size() < len)
                message += "[" + std::to_string(len - message.size()) +
                           "-byte body sent, not in Sofia's dump]";
            log_message(send ? "SIP OUT" : "SIP IN", message, log_hex);
            pos = end + 2;
            done = pos;
        }
        // Never empty the file: Sofia's stack thread appends to it while we
        // read. A message still being written is picked up next time.
        consumed += static_cast<std::streamoff>(done);
    }

    ~WireTrace() {
        if (!path.empty()) ::unlink(path.c_str());
    }
};

struct ControlSession;

struct SipClientImpl {
    WireTrace trace;
    Config config;
    su_home_t home[1];
    url_t* url = nullptr;
    su_root_t* root = nullptr;
    nua_t* nua = nullptr;
    nua_handle_t* handle = nullptr;
    int expected_event = kNoEvent;
    int status = 0;
    bool done = false;
    bool auth_attempted = false;  // one authenticated retry per request
    bool shutdown_done = false;
    std::string answer_sdp;  // SDP answer captured from the INVITE 200 OK

    // UAS (incoming call) state.
    bool incoming_invite = false;
    bool incoming_bye = false;
    bool incoming_cancel = false;
    std::string incoming_offer;         // SDP offer from the incoming INVITE
    nua_handle_t* incoming_handle = nullptr;

    // Serve mode.
    bool serve_mode = false;
    std::unique_ptr<sip::media::MediaWorker> worker;
    su_timer_t* register_timer = nullptr;  // periodic re-REGISTER

    // Control mode: set while control() runs.
    ControlSession* control = nullptr;
    nua_handle_t* call_handle = nullptr;
    bool call_auth_attempted = false;  // separate from the REGISTER's
    bool abandoning = false;           // the call is being cancelled
};

// Defined in sip_client.cpp.
void set_audio(sip::media::MediaWorker& worker, const Config& config);
void send_register(SipClientImpl* impl);
std::pair<std::string, int> advertise_endpoint(const Config& config, int local_port,
                                               int rtp_socket);

// The From header of a call, `"Name" <uri>` when there is a name (display_name, or an
// enrolled device's name); the plain address otherwise. Defined in sip_client.cpp.
std::string from_with_name(const std::string& from, const std::string& name);

// Defined in control_mode.cpp. True when the event has been dealt with.
bool control_event(SipClientImpl* impl, nua_event_t event, int status,
                   char const* phrase, nua_handle_t* nh, sip_t const* sip_msg);

}  // namespace sip::client
