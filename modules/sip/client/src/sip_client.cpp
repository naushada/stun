#include "sip_client.h"

#include "crypto.h"
#include "local_addr.h"
#include "media_worker.h"
#include "sdp.h"
#include "sip_media.h"
#include "stun_client.h"

#include "log.h"

#include <sofia-sip/msg.h>
#include <sofia-sip/msg_header.h>
#include <sofia-sip/nua.h>
#include <sofia-sip/nua_tag.h>
#include <sofia-sip/sip.h>
#include <sofia-sip/sip_header.h>
#include <sofia-sip/sip_protos.h>
#include <sofia-sip/sip_status.h>
#include <sofia-sip/sip_tag.h>
#include <sofia-sip/tport_tag.h>
#include <sofia-sip/su.h>
#include <sofia-sip/su_alloc.h>
#include <sofia-sip/su_wait.h>
#include <sofia-sip/url.h>

#include <stdlib.h>
#include <strings.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <optional>
#include <utility>
#include <vector>

namespace sip::client {

// "Not waiting for a response". Cannot be 0: that is nua_i_error.
constexpr int kNoEvent = -1;

namespace {

// Replace the digest response (derived from the password) in the credential
// headers, so logs can be shared.
std::string mask_digest(std::string message) {
    std::size_t line = 0;
    while (line < message.size()) {
        std::size_t end = message.find("\r\n", line);
        if (end == std::string::npos) end = message.size();
        if (end == line) break;  // end of headers
        const char* at = message.c_str() + line;
        if (::strncasecmp(at, "Authorization:", 14) == 0 ||
            ::strncasecmp(at, "Proxy-Authorization:", 20) == 0) {
            const std::size_t key = message.find("response=\"", line);
            if (key != std::string::npos && key < end) {
                const std::size_t value = key + 10;
                const std::size_t quote = message.find('"', value);
                if (quote != std::string::npos && quote < end) {
                    message.replace(value, quote - value, "***");
                    end = message.find("\r\n", line);
                }
            }
        }
        line = end + 2;
    }
    return message;
}

// One SIP message at debug level, as a single-line JSON record. With log_hex
// the exact bytes follow, unmasked, for replay (xxd -r -p).
void log_message(const char* direction, const std::string& message, bool log_hex) {
    const std::string text = mask_digest(message);
    if (!log_hex) {
        SIP_LOG_DEBUG("sip", "%s text=%s", direction, text.c_str());
        return;
    }
    const std::vector<uint8_t> bytes(message.begin(), message.end());
    SIP_LOG_DEBUG("sip", "%s text=%s hex=%s", direction, text.c_str(),
                  framework::hex_encode(bytes).c_str());
}

}  // namespace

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
};

namespace {

// The call's microphone and speaker: the specific setting, else audio_device.
void set_audio(sip::media::MediaWorker& worker, const Config& config) {
    worker.set_audio(config.mic_device.empty() ? config.audio_device : config.mic_device,
                     config.speaker_device.empty() ? config.audio_device
                                                   : config.speaker_device);
}

// Strip scheme, userinfo, and any ";params?query#fragment" from a SIP(S) URI,
// leaving "host[:port]", then parse it into a host/port pair.
std::optional<stun::client::Server> registrar_server(const std::string& registrar,
                                                     const std::string& default_port) {
    std::string s = registrar;
    if (s.rfind("sip:", 0) == 0) {
        s = s.substr(4);
    } else if (s.rfind("sips:", 0) == 0) {
        s = s.substr(5);
    }
    const auto at = s.rfind('@');
    if (at != std::string::npos) s = s.substr(at + 1);
    for (const char cut : {';', '?', '#'}) {
        const auto pos = s.find(cut);
        if (pos != std::string::npos) s = s.substr(0, pos);
    }
    if (s.empty()) return std::nullopt;
    return stun::client::parse_server(s, default_port);
}

// User part ("alice" in "sip:alice@example.com"), or "" when absent.
std::string aor_user(const std::string& aor) {
    std::size_t start = 0;
    if (aor.rfind("sip:", 0) == 0) start = 4;
    else if (aor.rfind("sips:", 0) == 0) start = 5;
    const auto at = aor.find('@', start);
    if (at == std::string::npos) return "";
    return aor.substr(start, at - start);
}

// Build the local bind URL from a resolved host, reusing the AoR's userinfo.
std::string make_local_url(const Config& config, const std::string& host) {
    std::string url = "sip:";
    const std::string user = aor_user(config.from);
    if (!user.empty()) url += user + "@";
    url += host;
    url += ":" + std::to_string(config.local_port);
    return url;
}

std::pair<std::string, int> advertise_endpoint(const Config& config, int local_port,
                                               int rtp_socket);

// Answer a 401/407 digest challenge. Returns true when the request is being
// retried with credentials, false when the challenge is the final result (no
// credentials, no realm, or the credentials were already rejected).
bool answer_challenge(SipClientImpl* impl, int status, nua_handle_t* nh,
                      sip_t const* sip_msg) {
    if (!nh || !sip_msg) return false;
    if (impl->config.username.empty() || impl->config.password.empty()) {
        SIP_LOG_WARNING("sip", "auth required (%d) but no username/password configured",
                        status);
        return false;
    }
    const msg_auth_t* challenge = status == 401 ? sip_msg->sip_www_authenticate
                                                : sip_msg->sip_proxy_authenticate;
    if (!challenge) return false;
    const char* realm = msg_params_find(challenge->au_params, "realm=");
    if (!realm) return false;
    const char* stale = msg_params_find(challenge->au_params, "stale=");
    const bool is_stale = stale && ::strcasecmp(stale, "true") == 0;
    if (impl->auth_attempted && !is_stale) {
        SIP_LOG_WARNING("sip", "credentials rejected (%d) for user '%s'", status,
                        impl->config.username.c_str());
        return false;
    }
    impl->auth_attempted = true;

    // Sofia's format is scheme:"realm":user:password; realm keeps its quotes.
    const std::string credentials = std::string(challenge->au_scheme) + ":" + realm +
                                    ":" + impl->config.username + ":" +
                                    impl->config.password;
    SIP_LOG_NOTICE("sip", "%d challenge: sending credentials for user '%s'", status,
                   impl->config.username.c_str());
    nua_authenticate(nh, NUTAG_AUTH(credentials.c_str()), TAG_NULL());
    return true;
}

// In serve mode, answer an incoming call: parse the offer, set up media, build
// the SDP answer, reply 200 OK, and start the media loop.
void answer_incoming_call(SipClientImpl* impl) {
    std::string remote_addr;
    int remote_port = 0;
    sip::sdp::parse_answer(impl->incoming_offer, remote_addr, remote_port);

    auto worker = std::make_unique<sip::media::MediaWorker>();
    worker->set_port_range({impl->config.rtp_port_min, impl->config.rtp_port_max});
    set_audio(*worker, impl->config);
    if (!worker->set_media(0, remote_addr, remote_port)) {
        if (impl->incoming_handle)
            nua_respond(impl->incoming_handle, SIP_500_INTERNAL_SERVER_ERROR, TAG_NULL());
        return;
    }

    const auto [answer_addr, answer_port] =
        advertise_endpoint(impl->config, worker->local_port(), worker->rtp_socket());
    const std::string answer_sdp = sip::sdp::build_offer(answer_addr, answer_port);

    if (impl->incoming_handle) {
        SIP_LOG_DEBUG("sip", "SIP OUT 200 OK to INVITE sdp=%s", answer_sdp.c_str());
        // SIPTAG_PAYLOAD_STR copies the body into Sofia's own home; allocating
        // in the long-lived client home would leak once per incoming call.
        nua_respond(impl->incoming_handle, SIP_200_OK,
                    SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                    SIPTAG_PAYLOAD_STR(answer_sdp.c_str()), TAG_NULL());
    }

    worker->start();
    impl->worker = std::move(worker);
    SIP_LOG_NOTICE("sip", "answered incoming call (rtp %s:%d)", answer_addr.c_str(),
                   answer_port);
}

// Send a REGISTER on `impl->handle` (which must already be created). The Expires
// is derived from the refresh interval.
void send_register(SipClientImpl* impl) {
    if (!impl->handle) return;
    impl->auth_attempted = false;
    const char* from = impl->config.from.c_str();
    const char* registrar = impl->config.registrar.c_str();
    const long long expires_s =
        std::max<long long>(1, impl->config.register_refresh_ms / 1000);  // SIP Expires is seconds
    const std::string expires = std::to_string(expires_s);

    // One short, filterable line; the message itself is logged from the wire
    // trace.
    SIP_LOG_DEBUG("sip", "SIP OUT REGISTER target=%s from=%s contact=%s expires=%s",
                  registrar, from,
                  impl->config.contact.empty() ? "(nua)" : impl->config.contact.c_str(),
                  expires.c_str());

    if (impl->config.contact.empty()) {
        nua_register(impl->handle, SIPTAG_FROM_STR(from), SIPTAG_TO_STR(registrar),
                     SIPTAG_EXPIRES_STR(expires.c_str()), TAG_NULL());
    } else {
        nua_register(impl->handle, SIPTAG_FROM_STR(from), SIPTAG_TO_STR(registrar),
                     SIPTAG_CONTACT_STR(impl->config.contact.c_str()),
                     SIPTAG_EXPIRES_STR(expires.c_str()), TAG_NULL());
    }
}

// Periodic re-REGISTER callback (runs on the Sofia root thread).
void re_register_cb(su_root_magic_t*, su_timer_t*, su_timer_arg_t* arg) {
    auto* impl = static_cast<SipClientImpl*>(arg);
    send_register(impl);
    SIP_LOG_NOTICE("sip", "re-REGISTER sent (refresh %d ms)",
                   impl->config.register_refresh_ms);
}

void callback(nua_event_t event, int status, char const* /*phrase*/, nua_t* nua,
              nua_magic_t* magic, nua_handle_t* nh, nua_hmagic_t* /*hmagic*/,
              sip_t const* sip_msg, tagi_t /*tags*/[]) {
    auto* impl = static_cast<SipClientImpl*>(magic);

    // status 0 marks the outgoing request (nua reports it while it is in
    // flight); everything else carries a received request or response.
    impl->trace.drain();

    // A challenge that we can answer is not a final result.
    if ((status == 401 || status == 407) &&
        (event == nua_r_register || event == nua_r_invite ||
         event == nua_r_message || event == nua_r_bye) &&
        answer_challenge(impl, status, nh, sip_msg))
        return;

    // nua_authenticate itself failed: no retry will follow.
    if (event == nua_r_authenticate && status >= 300) {
        SIP_LOG_WARNING("sip", "could not apply credentials (%d)", status);
        impl->status = status;
        impl->done = true;
        if (!impl->serve_mode) su_root_break(impl->root);
        return;
    }

    if (event == nua_i_invite) {
        // Incoming INVITE: capture the offer, then answer in serve mode or hand
        // control back to answer().
        impl->incoming_invite = true;
        impl->incoming_handle = nh;
        impl->incoming_offer.clear();
        if (sip_msg && sip_msg->sip_payload) {
            impl->incoming_offer.assign(sip_msg->sip_payload->pl_data,
                                        sip_msg->sip_payload->pl_len);
        }
        if (impl->serve_mode)
            answer_incoming_call(impl);
        else
            su_root_break(impl->root);
    } else if (event == nua_i_ack) {
        // ACK to our 200 OK — nothing to send.
    } else if (event == nua_i_bye) {
        impl->incoming_bye = true;
        if (nh) nua_respond(nh, SIP_200_OK, TAG_NULL());
        if (impl->serve_mode) {
            if (impl->worker) {
                impl->worker->stop();
                impl->worker.reset();
            }
        } else {
            su_root_break(impl->root);
        }
    } else if (event == nua_i_cancel) {
        impl->incoming_cancel = true;
        if (nh) nua_respond(nh, SIP_200_OK, TAG_NULL());
        if (!impl->serve_mode) su_root_break(impl->root);
    } else if (event == nua_i_message) {
        // Incoming MESSAGE: respond 200 OK.
        if (nh) nua_respond(nh, SIP_200_OK, TAG_NULL());
    } else if (event == nua_r_register && impl->serve_mode) {
        // 1xx responses (nua reports a 100 while the request is in flight) are
        // not a completed registration.
        if (status >= 200 && status < 300)
            SIP_LOG_NOTICE("sip", "registered (%d)", status);
        else if (status >= 300)
            SIP_LOG_WARNING("sip", "registration failed (%d)", status);
    } else if (event == impl->expected_event) {
        // nua invokes the callback with status 0 (and 1xx for INVITE) while the
        // request is still in flight; only a final response completes the wait.
        if (status < 200) return;
        impl->status = status;
        impl->done = true;
        if (event == nua_r_invite && status >= 200 && status < 300 && nh) {
            nua_ack(nh, TAG_NULL());
            // Capture the SDP answer body from the 200 OK.
            if (sip_msg && sip_msg->sip_payload) {
                impl->answer_sdp.assign(sip_msg->sip_payload->pl_data,
                                        sip_msg->sip_payload->pl_len);
            }
        }
        su_root_break(impl->root);
    } else if (event == nua_i_error) {
        SIP_LOG_WARNING("sip", "stack error (%d)", status);
    } else if (event == nua_r_shutdown) {
        impl->shutdown_done = true;
        su_root_break(impl->root);
    }
}

// Determine the address + port to advertise for `media` in SDP: the STUN-queried
// reflexive address when enabled, otherwise the configured media_addr.
std::pair<std::string, int> advertise_endpoint(const Config& config, int local_port,
                                               int rtp_socket) {
    std::string addr = config.media_addr.empty() ? "127.0.0.1" : config.media_addr;
    int port = local_port;
    if (config.stun_enabled && !config.stun_server.empty()) {
        stun::client::Server server = stun::client::parse_server(config.stun_server, "3478");
        auto reflexive = stun::client::query_reflexive_address_from(
            rtp_socket, server.host, server.port);
        if (reflexive) {
            addr = reflexive->address;
            port = reflexive->port;
        } else {
            SIP_LOG_WARNING("sip", "STUN failed; advertising %s:%d", addr.c_str(), port);
        }
    }
    return {addr, port};
}

}  // namespace

SipClient::SipClient(Config config) : impl_(std::make_unique<SipClientImpl>()) {
    impl_->config = std::move(config);
    su_home_init(impl_->home);
    impl_->root = su_root_create(nullptr);
    if (!impl_->root) return;

    // Bind the UA to a concrete local URL (avoids wildcard *:5060 and the
    // automatic outbound/NAT detection that comes with it). The host comes from
    // the explicit local_url when set, otherwise from the named interface or —
    // by default — the address the kernel routes to the registrar, so it follows
    // DHCP changes without per-machine config.
    std::string local_url = impl_->config.local_url;
    if (local_url.empty()) {
        std::optional<std::string> host;
        if (!impl_->config.local_interface.empty()) {
            host = interface_ipv4(impl_->config.local_interface);
            if (!host)
                SIP_LOG_WARNING("sip", "interface '%s' has no IPv4 address",
                                impl_->config.local_interface.c_str());
        } else {
            const auto server = registrar_server(impl_->config.registrar, "5060");
            if (server) {
                host = local_address_for(server->host, server->port);
                if (!host)
                    SIP_LOG_WARNING("sip", "could not resolve local address toward %s",
                                    impl_->config.registrar.c_str());
            } else {
                SIP_LOG_WARNING("sip", "could not parse registrar '%s'",
                                impl_->config.registrar.c_str());
            }
        }
        if (host) local_url = make_local_url(impl_->config, *host);
    }
    if (!local_url.empty())
        impl_->url = url_make(impl_->home, local_url.c_str());

    if (::logging::enabled(::logging::Level::Debug, "sip"))
        impl_->trace.open(impl_->config.log_hex);

    if (impl_->url) {
        impl_->nua = nua_create(impl_->root, callback,
                                reinterpret_cast<nua_magic_t*>(impl_.get()),
                                NUTAG_URL(impl_->url),
                                NUTAG_MEDIA_ENABLE(0),
                                NUTAG_OUTBOUND("no_natify no_options_keepalive no_validate"),
                                TAG_IF(!impl_->trace.path.empty(),
                                       TPTAG_DUMP(impl_->trace.path.c_str())),
                                TAG_NULL());
        nua_set_params(impl_->nua,
               NTATAG_SIPFLAGS(MSG_FLG_COMPACT),
               TAG_END());
    } else
        impl_->nua = nua_create(impl_->root, callback,
                                reinterpret_cast<nua_magic_t*>(impl_.get()),
                                NUTAG_MEDIA_ENABLE(0),
                                NUTAG_OUTBOUND("no_natify no_options_keepalive no_validate"),
                                TAG_IF(!impl_->trace.path.empty(),
                                       TPTAG_DUMP(impl_->trace.path.c_str())),
                                TAG_NULL());
}

SipClient::~SipClient() {
    if (impl_->register_timer) {
        su_timer_destroy(impl_->register_timer);
        impl_->register_timer = nullptr;
    }
    if (impl_->handle) {
        nua_handle_destroy(impl_->handle);
        impl_->handle = nullptr;
    }
    if (impl_->nua) {
        nua_shutdown(impl_->nua);
        // nua_destroy asserts nua_shutdown completed (nua_r_shutdown processed);
        // other pending events can break su_root_run early, so loop until done.
        impl_->shutdown_done = false;
        while (!impl_->shutdown_done) su_root_run(impl_->root);
        impl_->trace.drain();  // the last messages sent
        nua_destroy(impl_->nua);
        impl_->nua = nullptr;
    }
    if (impl_->root) {
        su_root_destroy(impl_->root);
        impl_->root = nullptr;
    }
    su_home_deinit(impl_->home);
}

bool SipClient::valid() const {
    return impl_->root != nullptr && impl_->nua != nullptr;
}

bool SipClient::run_until(int expected_event) {
    impl_->expected_event = expected_event;
    impl_->done = false;
    impl_->status = 0;
    su_root_run(impl_->root);
    impl_->expected_event = kNoEvent;
    return impl_->done && impl_->status >= 200 && impl_->status < 300;
}

bool SipClient::wait_for(bool& flag, std::chrono::milliseconds timeout) {
    if (timeout.count() <= 0) {
        while (!flag) su_root_run(impl_->root);
        return flag;
    }
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + timeout;
    while (!flag) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - clock::now());
        if (left.count() <= 0) return false;
        su_root_step(impl_->root, static_cast<su_duration_t>(left.count()));
    }
    return true;
}

bool SipClient::run() {
    if (!valid()) return false;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    send_register(impl_.get());
    return run_until(nua_r_register);
}

bool SipClient::message(const std::string& to, const std::string& body) {
    if (!valid()) return false;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    impl_->auth_attempted = false;
    SIP_LOG_DEBUG("sip", "SIP OUT MESSAGE target=%s body_bytes=%zu", to.c_str(),
                  body.size());
    nua_message(impl_->handle, SIPTAG_FROM_STR(impl_->config.from.c_str()),
                SIPTAG_TO_STR(to.c_str()),
                SIPTAG_CONTENT_TYPE_STR("text/plain"),
                SIPTAG_PAYLOAD_STR(body.c_str()), TAG_NULL());
    return run_until(nua_r_message);
}

bool SipClient::invite(const std::string& to, const std::string& offer) {
    if (!valid()) return false;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    impl_->auth_attempted = false;
    SIP_LOG_DEBUG("sip", "SIP OUT INVITE target=%s sdp=%s", to.c_str(),
                  offer.c_str());
    if (offer.empty()) {
        nua_invite(impl_->handle, SIPTAG_FROM_STR(impl_->config.from.c_str()),
                   SIPTAG_TO_STR(to.c_str()), TAG_NULL());
    } else {
        nua_invite(impl_->handle, SIPTAG_FROM_STR(impl_->config.from.c_str()),
                   SIPTAG_TO_STR(to.c_str()),
                   SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                   SIPTAG_PAYLOAD_STR(offer.c_str()), TAG_NULL());
    }
    return run_until(nua_r_invite);
}

bool SipClient::bye() {
    if (!valid() || !impl_->handle) return false;
    impl_->auth_attempted = false;
    nua_bye(impl_->handle, TAG_NULL());
    return run_until(nua_r_bye);
}

bool SipClient::call(const std::string& to) {
    // Create a local RTP session on an ephemeral port; the SDP offer advertises
    // its endpoint, and the peer's answer tells us where to send media.
    sip::media::MediaWorker media;
    if (!media.valid()) return false;
    set_audio(media, impl_->config);
    media.set_port_range({impl_->config.rtp_port_min, impl_->config.rtp_port_max});
    if (!media.set_media(0, "", 0)) return false;

    auto [offer_addr, offer_port] =
        advertise_endpoint(impl_->config, media.local_port(), media.rtp_socket());
    const std::string offer = sip::sdp::build_offer(offer_addr, offer_port);

    impl_->answer_sdp.clear();
    impl_->incoming_bye = false;
    if (!invite(to, offer)) return false;

    std::string remote_addr;
    int remote_port = 0;
    if (sip::sdp::parse_answer(impl_->answer_sdp, remote_addr, remote_port)) {
        media.set_remote(remote_addr, remote_port);
        media.start();
        SIP_LOG_NOTICE("sip", "media negotiated: offered %s:%d, remote %s:%d",
                       offer_addr.c_str(), offer_port, remote_addr.c_str(), remote_port);
        // Hold the call while media flows; the peer may hang up first.
        if (impl_->config.call_duration.count() > 0)
            wait_for(impl_->incoming_bye, impl_->config.call_duration);
    } else {
        SIP_LOG_WARNING("sip", "no SDP answer; media not set up");
    }

    media.stop();
    // A BYE from the peer has already been answered and released the call.
    const bool released = impl_->incoming_bye || bye();
    return released;
}

bool SipClient::answer(std::chrono::milliseconds timeout) {
    if (!valid()) return false;

    impl_->incoming_invite = false;
    impl_->incoming_bye = false;
    impl_->incoming_cancel = false;
    impl_->incoming_offer.clear();
    impl_->incoming_handle = nullptr;

    if (!wait_for(impl_->incoming_invite, timeout)) {
        SIP_LOG_WARNING("sip", "no incoming call (timeout or shutdown)");
        return false;
    }

    // Set up local media from the caller's SDP offer.
    sip::media::MediaWorker media;
    if (!media.valid()) {
        if (impl_->incoming_handle)
            nua_respond(impl_->incoming_handle, SIP_500_INTERNAL_SERVER_ERROR, TAG_NULL());
        return false;
    }
    set_audio(media, impl_->config);
    media.set_port_range({impl_->config.rtp_port_min, impl_->config.rtp_port_max});

    std::string remote_addr;
    int remote_port = 0;
    if (sip::sdp::parse_answer(impl_->incoming_offer, remote_addr, remote_port)) {
        SIP_LOG_NOTICE("sip", "media remote: rtp %s:%d", remote_addr.c_str(), remote_port);
    } else {
        SIP_LOG_WARNING("sip", "INVITE has no SDP offer");
    }
    if (!media.set_media(0, remote_addr, remote_port)) {
        if (impl_->incoming_handle)
            nua_respond(impl_->incoming_handle, SIP_500_INTERNAL_SERVER_ERROR, TAG_NULL());
        return false;
    }

    auto [answer_addr, answer_port] =
        advertise_endpoint(impl_->config, media.local_port(), media.rtp_socket());
    const std::string answer_sdp = sip::sdp::build_offer(answer_addr, answer_port);

    if (impl_->incoming_handle) {
        SIP_LOG_DEBUG("sip", "SIP OUT 200 OK to INVITE sdp=%s", answer_sdp.c_str());
        nua_respond(impl_->incoming_handle, SIP_200_OK,
                    SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                    SIPTAG_PAYLOAD_STR(answer_sdp.c_str()), TAG_NULL());
        SIP_LOG_NOTICE("sip", "answered incoming call (rtp %s:%d)", answer_addr.c_str(),
                       answer_port);
    }

    media.start();

    // Run until the peer sends BYE (or the timeout expires).
    if (!wait_for(impl_->incoming_bye, timeout)) {
        SIP_LOG_WARNING("sip", "call not released (no BYE)");
        media.stop();
        return false;
    }
    media.stop();
    return true;
}

bool SipClient::serve() {
    if (!valid()) return false;
    impl_->serve_mode = true;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    // Publish the Contact so the registrar can route inbound calls to us, then
    // re-REGISTER periodically before the registration expires.
    send_register(impl_.get());

    su_timer_t* timer = su_timer_create(su_root_task(impl_->root), 0);
    if (timer) {
        // Refresh at ~80% of the registration lifetime, not exactly at expiry.
        const long long interval =
            std::max<long long>(1, static_cast<long long>(impl_->config.register_refresh_ms) * 4 / 5);
        su_timer_set_interval(timer, re_register_cb, impl_.get(),
                              static_cast<su_duration_t>(interval));
        impl_->register_timer = timer;
    }

    // Run the event loop indefinitely; incoming calls are auto-answered by the
    // callback. Runs until the process is stopped (SIGINT/SIGTERM).
    su_root_run(impl_->root);
    return true;
}

}  // namespace sip::client
