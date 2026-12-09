// Control mode: the SIP client driven by line commands (softphone/SPEC.md).
// Everything here runs on the thread that owns the Sofia root, which also reads
// the commands, so there is no locking.

#include "control_protocol.h"
#include "lua_config.h"
#include "sdp.h"
#include "sip_client_impl.h"

#include <sofia-sip/nua_tag.h>
#include <sofia-sip/sip_status.h>
#include <sofia-sip/sip_tag.h>
#include <sofia-sip/url.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>

#include <cerrno>
#include <chrono>
#include <map>
#include <optional>

namespace sip::client {

namespace ctl = sip::control;
using Clock = std::chrono::steady_clock;

namespace {

// Longest wait for the peer to confirm a CANCEL or BYE. Short enough that QUIT
// finishes inside the launcher's grace period.
constexpr auto kHangupWait = std::chrono::seconds(2);
constexpr int kStepMs = 50;  // how often deadlines are looked at

// "sip:host" or "sip:old@host" with `user` as the user.
std::string with_user(const std::string& uri, const std::string& user) {
    const std::size_t colon = uri.find(':');
    if (colon == std::string::npos) return uri;
    const std::size_t at = uri.find('@', colon);
    return uri.substr(0, colon + 1) + user + "@" +
           uri.substr((at == std::string::npos ? colon : at) + 1);
}

// The caller's name in the From header of a call, as `"Name" <uri>`: it is what the
// callee's phone shows instead of the serial number. Only printable ASCII without a
// quote or backslash is kept (a name from the server is such a text already), at
// most 32 characters; nothing left means the plain address.
std::string from_with_name(const std::string& from, const std::string& name) {
    std::string clean;
    for (unsigned char c : name)
        if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\') clean += static_cast<char>(c);
    clean.erase(0, clean.find_first_not_of(' '));
    if (clean.size() > 32) clean.resize(32);
    clean.erase(clean.find_last_not_of(' ') + 1);
    if (clean.empty()) return from;
    return "\"" + clean + "\" <" + from + ">";
}

// A display name as the page may show it: the quotes of a quoted string and its
// backslashes taken off, at most 64 bytes. (Control bytes are dealt with when the
// event line is made.)
std::string display_text(const char* raw) {
    std::string text(raw);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
        text = text.substr(1, text.size() - 2);
    std::string result;
    for (std::size_t i = 0; i < text.size() && result.size() < 64; ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) ++i;
        result += text[i];
    }
    return result;
}

void use_account(Config& config, const std::string& user, const std::string& password) {
    config.username = user;
    config.password = password;
    config.from = with_user(config.from, user);
    config.registrar = with_user(config.registrar, user);
}

// What an enrolled device keeps besides its SIP login.
struct Device {
    std::string name;
    std::string list_password;  // never log it
    bool confirmed = false;     // the enrolment server knows we have these
};

}  // namespace

struct ControlSession {
    enum class Call { Idle, Calling, Ringing, Connected, Ending };

    SipClientImpl* impl = nullptr;
    int in_fd = -1;
    int out_fd = -1;
    int stop_fd = -1;
    int in_index = -1;  // su_root registrations
    int stop_index = -1;
    ctl::LineSplitter lines;
    Call call = Call::Idle;
    std::unique_ptr<sip::media::MediaWorker> media;
    std::string offer;
    std::string end_reason;  // reported when an Ending call is over
    Clock::time_point end_deadline;
    std::size_t rx_seen = 0;          // packets received when the peer was last heard
    Clock::time_point rx_changed;     // and when
    Clock::time_point ring_deadline;  // an incoming call that nobody answers
    std::string caller_addr;          // the media of an incoming call
    int caller_port = 0;
    bool ringing = false;
    bool registered = false;
    bool has_account = true;  // false: nothing to register with yet
    bool trying_account = false;  // an ACCOUNT awaits the registrar's answer
    Config previous;  // to go back to if it is refused
    std::optional<Device> device;  // saved with the account
    std::optional<Device> new_device;  // goes with the account being tried
    bool had_account = false;
    bool quitting = false;
    bool output_failed = false;
    std::chrono::milliseconds refresh{0};
    std::chrono::milliseconds retry_delay{0};  // 0 = the last REGISTER worked
    Clock::time_point next_register;

    void emit(ctl::EventType type, const std::string& text = "", int code = 0) {
        if (output_failed) return;
        const std::string line = ctl::format_event({type, code, text});
        // A line is under PIPE_BUF, so a pipe takes all of it or none.
        if (::write(out_fd, line.data(), line.size()) !=
            static_cast<ssize_t>(line.size())) {
            SIP_LOG_ERROR("sip", "cannot write events: ending");
            output_failed = true;
            quit();
        }
    }

    void error(const std::string& text) { emit(ctl::EventType::Error, text); }

    void unwatch(int& index) {
        if (index < 0) return;
        su_root_deregister(impl->root, index);
        index = -1;
    }

    // The call is over: release it and say why.
    void finish_call(const std::string& reason) {
        if (media) media->stop();
        media.reset();
        if (impl->call_handle) nua_handle_destroy(impl->call_handle);
        impl->call_handle = nullptr;
        impl->abandoning = false;
        call = Call::Idle;
        emit(ctl::EventType::Ended, reason);
    }

    // Wait for the peer to confirm, but not for ever.
    void ending(const std::string& reason) {
        call = Call::Ending;
        end_reason = reason;
        end_deadline = Clock::now() + kHangupWait;
    }

    void send_bye(const std::string& reason) {
        if (media) media->stop();
        ending(reason);
        impl->call_auth_attempted = false;
        nua_bye(impl->call_handle, TAG_NULL());
    }

    // An incoming call is ringing: refuse it and say why it is over.
    void refuse(const std::string& reason, bool timed_out = false) {
        if (impl->call_handle) {
            if (timed_out) nua_respond(impl->call_handle, SIP_480_TEMPORARILY_UNAVAILABLE, TAG_NULL());
            else nua_respond(impl->call_handle, SIP_486_BUSY_HERE, TAG_NULL());
        }
        finish_call(reason);
    }

    void answer() {
        if (call != Call::Ringing) {
            error("no incoming call");
            return;
        }
        media = std::make_unique<sip::media::MediaWorker>();
        set_audio(*media, impl->config);
        media->set_port_range({impl->config.rtp_port_min, impl->config.rtp_port_max});
        if (!media->valid() || !media->set_media(0, caller_addr, caller_port)) {
            nua_respond(impl->call_handle, SIP_500_INTERNAL_SERVER_ERROR, TAG_NULL());
            finish_call("cannot set up the call");
            return;
        }
        const auto [addr, port] =
            advertise_endpoint(impl->config, media->local_port(), media->rtp_socket());
        offer = sip::sdp::build_offer(addr, port);
        SIP_LOG_DEBUG("sip", "SIP OUT 200 OK to INVITE sdp=%s", offer.c_str());
        nua_respond(impl->call_handle, SIP_200_OK, SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                    SIPTAG_PAYLOAD_STR(offer.c_str()), TAG_NULL());
        media->start();
        call = Call::Connected;
        rx_seen = 0;
        rx_changed = Clock::now();
        SIP_LOG_NOTICE("sip", "answered an incoming call (media %s:%d)", caller_addr.c_str(),
                       caller_port);
        emit(ctl::EventType::Connected);
    }

    // A new INVITE. Only one call at a time: any other gets 486.
    void incoming(nua_handle_t* nh, sip_t const* sip_msg) {
        if (call != Call::Idle || quitting || !has_account || trying_account) {
            nua_respond(nh, SIP_486_BUSY_HERE, TAG_NULL());
            nua_handle_destroy(nh);
            return;
        }
        std::string offer_sdp;
        if (sip_msg && sip_msg->sip_payload)
            offer_sdp.assign(sip_msg->sip_payload->pl_data, sip_msg->sip_payload->pl_len);
        std::string addr;
        int port = 0;
        if (!sip::sdp::parse_answer(offer_sdp, addr, port)) {
            nua_respond(nh, SIP_488_NOT_ACCEPTABLE, TAG_NULL());
            nua_handle_destroy(nh);
            return;
        }
        std::string who = "unknown";
        std::string name;
        if (sip_msg && sip_msg->sip_from) {
            char text[256];
            if (url_e(text, sizeof(text), sip_msg->sip_from->a_url) > 0) who = text;
            if (sip_msg->sip_from->a_display) name = display_text(sip_msg->sip_from->a_display);
        }
        for (char& c : who)
            if (c == ' ') c = '_';
        impl->call_handle = nh;
        caller_addr = addr;
        caller_port = port;
        call = Call::Ringing;
        ring_deadline = Clock::now() + impl->config.ring_timeout;
        // The caller is not named in the log: a URI can carry a login.
        SIP_LOG_NOTICE("sip", "incoming call");
        nua_respond(nh, SIP_180_RINGING, TAG_NULL());
        emit(ctl::EventType::Incoming, name.empty() ? who : who + " " + name);
        if (impl->config.auto_answer) answer();
    }

    void hangup() {
        if (call == Call::Ringing) {
            refuse("declined");
        } else if (call == Call::Calling) {
            ending("cancelled");
            impl->abandoning = true;
            nua_cancel(impl->call_handle, TAG_NULL());
        } else if (call == Call::Connected) {
            send_bye("hung up");
        }
    }

    void quit() {
        if (quitting) return;
        quitting = true;
        unwatch(in_index);
        unwatch(stop_index);
        hangup();
    }

    void load_account() {
        if (impl->config.account_file.empty()) return;
        framework::LuaConfig file;
        if (!file.load_file(impl->config.account_file))
            SIP_LOG_WARNING("sip", "cannot read the saved account");
        const auto saved = file.string_table("account");
        const auto user = saved.find("username");
        const auto password = saved.find("password");
        if (user != saved.end() && password != saved.end() && !user->second.empty())
            use_account(impl->config, user->second, password->second);
        const auto name = saved.find("name");
        const auto list = saved.find("list_password");
        if (user != saved.end() && password != saved.end() && name != saved.end() &&
            list != saved.end()) {
            const auto confirmed = saved.find("confirmed");
            device = Device{name->second, list->second,
                            confirmed != saved.end() && confirmed->second == "yes"};
        }
        has_account = !impl->config.username.empty() && !impl->config.password.empty();
    }

    bool save_account(const std::optional<Device>& with) {
        std::map<std::string, std::string> values = {{"username", impl->config.username},
                                                     {"password", impl->config.password}};
        if (with) {
            values["name"] = with->name;
            values["list_password"] = with->list_password;
            values["confirmed"] = with->confirmed ? "yes" : "no";
        }
        return framework::lua_file::write_table(impl->config.account_file, "account", values);
    }

    // The SIP password goes out only while the server still has to be told.
    void report_device() {
        if (!device) return;
        emit(ctl::EventType::Device,
             device->list_password + " " + (device->confirmed ? "-" : impl->config.password) +
                 " " + device->name);
    }

    void confirmed() {
        if (!device || trying_account) {
            error("no device to confirm");
            return;
        }
        Device now = *device;
        now.confirmed = true;
        if (!save_account(now)) {
            error("cannot save the account");
            return;
        }
        device = now;
        report_device();
    }

    // A new registration handle, so nothing of the old login is reused. False
    // if it cannot be made.
    bool register_afresh() {
        if (impl->handle) nua_handle_destroy(impl->handle);
        impl->handle = nua_handle(impl->nua, nullptr, TAG_NULL());
        if (!impl->handle) return false;
        registered = false;
        retry_delay = std::chrono::milliseconds(0);
        next_register = Clock::now() + refresh;
        send_register(impl);
        return true;
    }

    void change_account(const std::string& user, const std::string& password,
                        std::optional<Device> with = std::nullopt) {
        if (impl->config.account_file.empty()) {
            error("no account file configured");
        } else if (call != Call::Idle) {
            error("cannot change the account during a call");
        } else if (trying_account) {
            error("account change in progress");
        } else {
            previous = impl->config;
            had_account = has_account;
            new_device = std::move(with);
            use_account(impl->config, user, password);
            has_account = true;
            trying_account = true;
            if (!register_afresh()) error("cannot register");
        }
    }

    // The registrar has answered for a new account: keep it or go back.
    void account_answer(int status) {
        trying_account = false;
        if (status < 300) {
            const bool saved = save_account(new_device);
            if (saved) device = new_device;
            else error("cannot save the account");
            registered = true;
            emit(ctl::EventType::Registered);
            if (saved) report_device();
            return;
        }
        SIP_LOG_WARNING("sip", "new account refused (%d)", status);
        impl->config = previous;
        has_account = had_account;
        emit(ctl::EventType::RegisterFailed, "", status);
        if (has_account) {
            register_afresh();
        } else {
            nua_handle_destroy(impl->handle);
            impl->handle = nua_handle(impl->nua, nullptr, TAG_NULL());
            emit(ctl::EventType::NeedAccount);
        }
    }

    void start_call(const std::string& to) {
        if (!has_account) {
            error("no account");
            return;
        }
        if (call != Call::Idle) {
            error("already in a call");
            return;
        }
        media = std::make_unique<sip::media::MediaWorker>();
        set_audio(*media, impl->config);
        media->set_port_range({impl->config.rtp_port_min, impl->config.rtp_port_max});
        if (media->valid() && media->set_media(0, "", 0))
            impl->call_handle = nua_handle(impl->nua, nullptr, TAG_NULL());
        if (!impl->call_handle) {
            media.reset();
            error("cannot set up the call");
            return;
        }
        // The STUN query, when enabled, blocks here until it answers or times out.
        const auto [addr, port] =
            advertise_endpoint(impl->config, media->local_port(), media->rtp_socket());
        offer = sip::sdp::build_offer(addr, port);

        call = Call::Calling;
        ringing = false;
        impl->call_auth_attempted = false;
        impl->abandoning = false;
        SIP_LOG_DEBUG("sip", "SIP OUT INVITE target=%s sdp=%s", to.c_str(), offer.c_str());
        const std::string from = from_with_name(impl->config.from,
                                                device ? device->name : impl->config.display_name);
        nua_invite(impl->call_handle, SIPTAG_FROM_STR(from.c_str()),
                   SIPTAG_TO_STR(to.c_str()), SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                   SIPTAG_PAYLOAD_STR(offer.c_str()), TAG_NULL());
    }

    void command(const ctl::Line& line) {
        if (quitting) return;
        if (line.too_long) {
            error("line too long");
            return;
        }
        const auto parsed = ctl::parse_command(line.text);
        if (!parsed) {
            error("unknown command");
            return;
        }
        switch (parsed->type) {
            case ctl::CommandType::Call: start_call(parsed->uri); break;
            case ctl::CommandType::Hangup:
                if (call == Call::Idle) error("no call");
                else hangup();
                break;
            case ctl::CommandType::Quit: quit(); break;
            case ctl::CommandType::Account:
                change_account(parsed->username, parsed->password);
                break;
            case ctl::CommandType::Enrol:
                change_account(parsed->username, parsed->password,
                               Device{parsed->name, parsed->list_password, false});
                break;
            case ctl::CommandType::Confirmed: confirmed(); break;
            case ctl::CommandType::Answer: answer(); break;
            case ctl::CommandType::Decline:
                if (call == Call::Ringing) refuse("declined");
                else error("no incoming call");
                break;
        }
    }

    void read_commands() {
        char buf[1024];
        const ssize_t n = ::read(in_fd, buf, sizeof(buf));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
        if (n <= 0) {  // the UI is gone
            quit();
            return;
        }
        for (const auto& line : lines.feed({buf, static_cast<std::size_t>(n)}))
            command(line);
    }

    void on_register(int status) {
        if (status < 200) return;
        if (trying_account) {
            account_answer(status);
            return;
        }
        if (status < 300) {
            if (!registered) emit(ctl::EventType::Registered);
            registered = true;
            retry_delay = std::chrono::milliseconds(0);
            next_register = Clock::now() + refresh;
        } else {
            registered = false;
            SIP_LOG_WARNING("sip", "registration failed (%d)", status);
            retry_later(status);
            emit(ctl::EventType::RegisterFailed, "", status);
        }
    }

    // Back off after a failure. Refused credentials wait the longest at once:
    // hammering a server with a wrong password can get the address banned.
    void retry_later(int status) {
        const auto longest = std::chrono::milliseconds(
            std::max(1, impl->config.register_retry_max_ms));
        const auto first = std::chrono::milliseconds(
            std::max(1, impl->config.register_retry_ms));
        const bool refused = status == 401 || status == 403 || status == 407;
        if (refused) retry_delay = longest;
        else if (retry_delay.count() == 0) retry_delay = std::min(first, longest);
        else retry_delay = std::min(retry_delay * 2, longest);
        next_register = Clock::now() + retry_delay;
        SIP_LOG_NOTICE("sip", "retrying registration in %lld ms",
                       static_cast<long long>(retry_delay.count()));
    }

    void on_invite_response(int status, const char* phrase, sip_t const* sip_msg) {
        if (status < 200) {
            if ((status == 180 || status == 183) && !ringing && call == Call::Calling) {
                ringing = true;
                emit(ctl::EventType::Ringing);
            }
            return;
        }
        if (status >= 300) {
            if (call == Call::Ending) {
                finish_call(end_reason);
            } else if (call == Call::Calling) {
                finish_call(std::to_string(status) + " " + (phrase ? phrase : ""));
            }
            return;
        }

        // Sofia has already sent the ACK.
        if (call == Call::Ending) {  // answered as we cancelled
            send_bye(end_reason);
            return;
        }
        if (call != Call::Calling) return;  // repeated 200, or a re-INVITE's

        std::string answer, remote_addr;
        int remote_port = 0;
        if (sip_msg && sip_msg->sip_payload)
            answer.assign(sip_msg->sip_payload->pl_data, sip_msg->sip_payload->pl_len);
        if (!sip::sdp::parse_answer(answer, remote_addr, remote_port)) {
            send_bye("no SDP answer");
            return;
        }
        media->set_remote(remote_addr, remote_port);
        media->start();
        call = Call::Connected;
        rx_seen = 0;
        rx_changed = Clock::now();
        SIP_LOG_NOTICE("sip", "media negotiated: remote %s:%d", remote_addr.c_str(),
                       remote_port);
        emit(ctl::EventType::Connected);
    }

    // An incoming call that nobody answered.
    void check_ringing() {
        if (call == Call::Ringing && Clock::now() >= ring_deadline) {
            SIP_LOG_NOTICE("sip", "incoming call not answered");
            refuse("not answered", true);
        }
    }

    // A call whose peer has gone quiet: its hang-up may never have arrived.
    // Audio counts (any packet); the time restarts at every packet.
    void check_media() {
        const auto limit = impl->config.media_timeout;
        if (call != Call::Connected || !media || limit.count() <= 0) return;
        const auto now = Clock::now();
        const std::size_t received = media->packets_received();
        if (received != rx_seen) {
            rx_seen = received;
            rx_changed = now;
        } else if (now - rx_changed >= limit) {
            SIP_LOG_WARNING("sip", "no audio from the peer for %lld ms: ending the call",
                            static_cast<long long>(limit.count()));
            send_bye("no audio from peer");
        }
    }

    // Deadlines, looked at between events.
    bool done() {
        check_media();
        check_ringing();
        if (call == Call::Ending && Clock::now() >= end_deadline) {
            SIP_LOG_WARNING("sip", "no reply to hang-up: giving up");
            finish_call(end_reason);
        }
        return quitting && call == Call::Idle;
    }
};

namespace {

int on_command_input(su_root_magic_t*, su_wait_t*, su_wakeup_arg_t* arg) {
    reinterpret_cast<ControlSession*>(arg)->read_commands();
    return 0;
}

int on_stop(su_root_magic_t*, su_wait_t*, su_wakeup_arg_t* arg) {
    reinterpret_cast<ControlSession*>(arg)->quit();
    return 0;
}

// Returns the registration index, or -1.
int watch(su_root_t* root, int fd, su_wakeup_f callback, ControlSession* session) {
    su_wait_t wait[1] = {SU_WAIT_INIT};
    if (su_wait_create(wait, fd, SU_WAIT_IN | SU_WAIT_HUP) < 0) return -1;
    return su_root_register(root, wait, callback,
                            reinterpret_cast<su_wakeup_arg_t*>(session), 0);
}

}  // namespace

bool control_event(SipClientImpl* impl, nua_event_t event, int status,
                   char const* phrase, nua_handle_t* nh, sip_t const* sip_msg) {
    ControlSession& session = *impl->control;
    const bool current = nh && nh == impl->call_handle;

    if (event == nua_r_register) {
        if (nh == impl->handle) session.on_register(status);  // not a replaced one
    } else if (event == nua_i_invite) {
        if (current) {  // re-INVITE within our call (session refresh)
            nua_respond(nh, SIP_200_OK, SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                        SIPTAG_PAYLOAD_STR(session.offer.c_str()), TAG_NULL());
        } else if (nh) {
            session.incoming(nh, sip_msg);
        }
    } else if (event == nua_i_cancel) {
        // The caller gave up. Sofia has answered the CANCEL and the INVITE (487).
        if (current && session.call == ControlSession::Call::Ringing)
            session.finish_call("caller cancelled");
    } else if (event == nua_r_invite) {
        if (current) session.on_invite_response(status, phrase, sip_msg);
    } else if (event == nua_r_bye) {
        if (current && status >= 200) session.finish_call(session.end_reason);
    } else if (event == nua_i_bye) {
        if (current) session.finish_call("peer hung up");
    } else {
        return false;  // shutdown, errors, MESSAGE: as in the other modes
    }
    return true;
}

bool SipClient::control(int in_fd, int out_fd, int stop_fd) {
    if (!valid()) return false;
    ::signal(SIGPIPE, SIG_IGN);

    // A UI that stops reading must not stall signalling. Only for pipes: on a
    // terminal the flag would be shared with stderr.
    struct stat info {};
    if (::fstat(out_fd, &info) == 0 && S_ISFIFO(info.st_mode))
        ::fcntl(out_fd, F_SETFL, ::fcntl(out_fd, F_GETFL) | O_NONBLOCK);

    ControlSession session;
    session.impl = impl_.get();
    session.in_fd = in_fd;
    session.out_fd = out_fd;
    session.stop_fd = stop_fd;
    session.in_index = watch(impl_->root, in_fd, on_command_input, &session);
    if (stop_fd >= 0)
        session.stop_index = watch(impl_->root, stop_fd, on_stop, &session);
    if (session.in_index < 0 || (stop_fd >= 0 && session.stop_index < 0)) {
        SIP_LOG_ERROR("sip", "cannot watch the command input (it must be a pipe or terminal)");
        session.unwatch(session.in_index);
        session.unwatch(session.stop_index);
        return false;
    }

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) {
        session.unwatch(session.in_index);
        session.unwatch(session.stop_index);
        return false;
    }
    // Re-REGISTER at 80% of the lifetime; sooner after a failure.
    session.refresh = std::chrono::milliseconds(
        std::max<long long>(1, static_cast<long long>(impl_->config.register_refresh_ms) * 4 / 5));
    session.next_register = Clock::now() + session.refresh;
    impl_->control = &session;
    session.load_account();
    session.report_device();
    if (session.has_account)
        send_register(impl_.get());
    else
        session.emit(ctl::EventType::NeedAccount);

    while (!session.done()) {
        su_root_step(impl_->root, kStepMs);
        if (!session.quitting && session.has_account && !session.trying_account &&
            Clock::now() >= session.next_register) {
            // Until the answer arrives and says otherwise.
            session.next_register = Clock::now() + session.refresh;
            send_register(impl_.get());
        }
    }

    impl_->control = nullptr;  // the destructor unregisters
    return !session.output_failed;
}

}  // namespace sip::client
