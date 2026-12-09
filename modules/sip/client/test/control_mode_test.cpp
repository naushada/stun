// Drives SipClient::control() through pipes, with a scripted SIP peer that acts
// as both registrar and callee.
#include "crypto.h"
#include "log.h"
#include "lua_config.h"
#include "sdp.h"
#include "sip_client.h"
#include "udp_socket.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        const std::string g = (got), w = (want);                             \
        if (g != w) {                                                        \
            std::printf("FAIL %s:%d: got [%s], want [%s]\n", __FILE__,       \
                        __LINE__, g.c_str(), w.c_str());                     \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

uint16_t bound_port(framework::UdpSocket& s) {
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    s.local_address(reinterpret_cast<sockaddr*>(&addr), &len);
    return ntohs(addr.sin_port);
}

std::string header(const std::string& msg, const std::string& name,
                   const std::string& compact) {
    std::istringstream in(msg);
    std::string line;
    while (std::getline(in, line) && line != "\r") {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        while (!key.empty() && key.back() == ' ') key.pop_back();
        if (key != name && key != compact) continue;
        std::string value = line.substr(colon + 1);
        while (!value.empty() && value.front() == ' ') value.erase(0, 1);
        if (!value.empty() && value.back() == '\r') value.pop_back();
        return value;
    }
    return "";
}

struct Script {
    std::string register_status = "200 OK";
    int register_failures = -1;  // after this many, answer 200 OK; -1 = never
    bool silent_invite = false;  // never answer an INVITE
    bool ring = true;
    std::string invite_status = "200 OK";  // "" = keep ringing
    bool challenge_invite = false;         // 407 once
    std::string password;  // if set, REGISTER needs a digest login with it
};

std::string md5_hex(const std::string& s) {
    return framework::hex_encode(framework::md5(s));
}

// Value of a digest parameter (quoted or bare).
std::string param(const std::string& value, const std::string& name) {
    auto pos = value.find(" " + name + "=");
    if (pos == std::string::npos) pos = value.find("," + name + "=");
    if (pos == std::string::npos) return "";
    pos += name.size() + 2;
    const bool quoted = pos < value.size() && value[pos] == '"';
    if (quoted) ++pos;
    const auto end = value.find(quoted ? '"' : ',', pos);
    return value.substr(pos, end == std::string::npos ? end : end - pos);
}

class Peer {
public:
    explicit Peer(Script script = {}) : script_(std::move(script)), sock_(AF_INET), rtp_(AF_INET) {
        sock_.bind(0);
        rtp_.bind(0);
        port_ = bound_port(sock_);
        timeval tv{0, 50000};
        ::setsockopt(sock_.fd(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        thread_ = std::thread([this] { run(); });
    }
    ~Peer() {
        stop_ = true;
        thread_.join();
    }
    std::string uri(const std::string& user) const {
        return "sip:" + user + "@127.0.0.1:" + std::to_string(port_);
    }
    // From header of the last REGISTER that was accepted.
    std::string registered_from() {
        std::lock_guard<std::mutex> lock(mutex_);
        return registered_from_;
    }
    // Requests received with this method (responses count as "SIP/2.0").
    int seen(const std::string& method) {
        std::lock_guard<std::mutex> lock(mutex_);
        int n = 0;
        for (const auto& m : log_) n += m.rfind(method + " ", 0) == 0;
        return n;
    }
    bool wait_seen(const std::string& what, std::chrono::milliseconds limit = 3s) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& m : log_)
                    if (m.rfind(what, 0) == 0) return true;
            }
            std::this_thread::sleep_for(20ms);
        }
        return false;
    }
    // End the established call from our side.
    void send_bye() {
        std::lock_guard<std::mutex> lock(mutex_);
        send_request("BYE", header(invite_, "To", "t") + ";tag=peer",
                     header(invite_, "From", "f"), header(invite_, "Call-ID", "i"));
    }
    // Call the client.
    // `sdp`: with an offer (the peer's media port is ours), else without a body.
    // `display`: the caller's name in From, if any.
    void send_invite(const std::string& client_uri, bool sdp = false,
                     const std::string& display = "", const std::string& call_id = "incoming-1") {
        std::lock_guard<std::mutex> lock(mutex_);
        target_ = client_uri;
        send_request("INVITE",
                     (display.empty() ? "" : "\"" + display + "\" ") +
                         "<sip:carol@127.0.0.1>;tag=c1",
                     "<" + client_uri + ">", call_id,
                     sdp ? sip::sdp::build_offer("127.0.0.1", bound_port(rtp_)) : "");
    }
    // The caller gives up before an answer.
    void send_cancel() {
        std::lock_guard<std::mutex> lock(mutex_);
        send_request("CANCEL", "<sip:carol@127.0.0.1>;tag=c1", "<" + target_ + ">", incoming_id_);
    }
    // The caller ends the call it made, after the client answered.
    void send_bye_to_client() {
        std::lock_guard<std::mutex> lock(mutex_);
        send_request("BYE", "<sip:carol@127.0.0.1>;tag=c1", answered_to_, incoming_id_, "", 8);
    }
    // Packets from the client's audio, which arrive on our media port.
    int rtp_received() {
        int n = 0;
        char buf[2048];
        timeval tv{0, 1000};
        ::setsockopt(rtp_.fd(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        sockaddr_in from{};
        socklen_t len = sizeof(from);
        while (rtp_.receive_from(reinterpret_cast<sockaddr*>(&from), &len, buf, sizeof(buf)) > 0) ++n;
        return n;
    }

private:
    void send_request(const std::string& method, const std::string& from,
                      const std::string& to, const std::string& call_id,
                      const std::string& body = "", int cseq = 7) {
        std::string target = target_;
        if (method == "BYE" && !invite_.empty()) {
            const std::string contact = header(invite_, "Contact", "m");
            const auto open = contact.find('<');
            target = open == std::string::npos
                         ? contact
                         : contact.substr(open + 1, contact.find('>') - open - 1);
        }
        const std::string msg =
            method + " " + target + " SIP/2.0\r\nVia: SIP/2.0/UDP 127.0.0.1:" +
            std::to_string(port_) + ";branch=z9hG4bK-" + (method == "CANCEL" ? "INVITE" : method) +
            call_id.substr(0, 6) +
            "\r\nMax-Forwards: 70\r\nFrom: " + from + "\r\nTo: " + to +
            "\r\nCall-ID: " + call_id + "\r\nCSeq: " + std::to_string(cseq) + " " + method +
            "\r\nContact: <" + uri("peer") + ">\r\n" +
            (body.empty() ? "" : "Content-Type: application/sdp\r\n") +
            "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        send(msg, client_);
    }
    void send(const std::string& msg, sockaddr_in to) {
        sock_.send_to(reinterpret_cast<sockaddr*>(&to), sizeof(to), msg.data(), msg.size());
    }
    void reply(const std::string& req, const std::string& status,
               const std::string& extra = "", const std::string& body = "") {
        std::string to = header(req, "To", "t");
        if (to.find(";tag=") == std::string::npos) to += ";tag=peer";
        send("SIP/2.0 " + status + "\r\nVia: " + header(req, "Via", "v") + "\r\nFrom: " +
                 header(req, "From", "f") + "\r\nTo: " + to + "\r\nCall-ID: " +
                 header(req, "Call-ID", "i") + "\r\nCSeq: " + header(req, "CSeq", "") +
                 "\r\nContact: <" + uri("peer") + ">\r\n" + extra +
                 (body.empty() ? "" : "Content-Type: application/sdp\r\n") +
                 "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body,
             client_);
    }
    void run() {
        char buf[8192];
        while (!stop_) {
            sockaddr_in from{};
            socklen_t len = sizeof(from);
            const ssize_t n = sock_.receive_from(reinterpret_cast<sockaddr*>(&from), &len,
                                                 buf, sizeof(buf));
            if (n <= 0) continue;
            const std::string msg(buf, static_cast<std::size_t>(n));
            const std::string method = msg.substr(0, msg.find(' '));
            std::lock_guard<std::mutex> lock(mutex_);
            client_ = from;
            log_.push_back(msg);
            if (msg.rfind("SIP/2.0 200", 0) == 0 && header(msg, "CSeq", "").find("INVITE") != std::string::npos &&
                header(msg, "Call-ID", "i") == incoming_id_) {
                answered_to_ = header(msg, "To", "t");  // with the client's tag
                send_request("ACK", "<sip:carol@127.0.0.1>;tag=c1", answered_to_, incoming_id_);
                continue;
            }
            if (method == "REGISTER" && !script_.password.empty()) {
                const std::string auth = header(msg, "Authorization", "");
                const std::string ha1 = md5_hex(param(auth, "username") + ":t:" + script_.password);
                const std::string ha2 = md5_hex("REGISTER:" + param(auth, "uri"));
                if (!auth.empty() && param(auth, "response") == md5_hex(ha1 + ":n1:" + ha2)) {
                    registered_from_ = header(msg, "From", "f");
                    reply(msg, "200 OK");
                } else {
                    reply(msg, "401 Unauthorized",
                          "WWW-Authenticate: Digest realm=\"t\", nonce=\"n1\"\r\n");
                }
            } else if (method == "REGISTER") {
                const bool recovered = script_.register_failures == 0;
                if (script_.register_failures > 0) --script_.register_failures;
                reply(msg, recovered ? "200 OK" : script_.register_status);
            } else if (method == "INVITE") {
                invite_ = msg;
                if (script_.silent_invite) continue;
                if (script_.challenge_invite &&
                    header(msg, "Proxy-Authorization", "").empty()) {
                    reply(msg, "407 Proxy Authentication Required",
                          "Proxy-Authenticate: Digest realm=\"t\", nonce=\"n1\"\r\n");
                    continue;
                }
                if (script_.ring) reply(msg, "180 Ringing");
                if (script_.invite_status == "200 OK")
                    reply(msg, "200 OK", "",
                          sip::sdp::build_offer("127.0.0.1", bound_port(rtp_)));
                else if (!script_.invite_status.empty())
                    reply(msg, script_.invite_status);
            } else if (method == "BYE") {
                reply(msg, "200 OK");
            } else if (method == "CANCEL") {
                reply(msg, "200 OK");
                reply(invite_, "487 Request Terminated");
            }
        }
    }

    Script script_;
    framework::UdpSocket sock_;
    framework::UdpSocket rtp_;
    uint16_t port_ = 0;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::vector<std::string> log_;
    std::string invite_;
    std::string target_;
    std::string incoming_id_ = "incoming-1";
    std::string answered_to_;
    std::string registered_from_;
    sockaddr_in client_{};
    std::thread thread_;

public:
    // The From header of the last INVITE.
    std::string invite_from() {
        std::lock_guard<std::mutex> lock(mutex_);
        return header(invite_, "From", "f");
    }

    // Audio from the peer: `count` RTP packets (u-law silence) to the client's media port,
    // which is the one in the INVITE's SDP.
    void send_rtp(int count) {
        int port = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto m = invite_.find("m=audio ");
            if (m != std::string::npos) port = std::atoi(invite_.c_str() + m + 8);
        }
        if (port <= 0) return;
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(static_cast<uint16_t>(port));
        ::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
        for (int i = 0; i < count; ++i) {
            unsigned char packet[12 + 160] = {0x80, 0x00};
            packet[2] = static_cast<unsigned char>(rtp_seq_ >> 8);
            packet[3] = static_cast<unsigned char>(rtp_seq_);
            const uint32_t ts = rtp_seq_ * 160u;
            for (int b = 0; b < 4; ++b) packet[4 + b] = static_cast<unsigned char>(ts >> (24 - 8 * b));
            packet[8] = 0x12; packet[9] = 0x34; packet[10] = 0x56; packet[11] = 0x78;  // an SSRC
            for (int b = 12; b < 172; ++b) packet[b] = 0xff;  // u-law silence
            ++rtp_seq_;
            rtp_.send_to(reinterpret_cast<sockaddr*>(&to), sizeof(to), packet, sizeof(packet));
        }
    }

private:
    uint16_t rtp_seq_ = 1;
};

// The client in control mode on its own thread, driven through pipes.
class Client {
public:
    Client(const Peer& peer, const std::string& password = "",
           std::chrono::milliseconds retry = 5s,
           std::chrono::milliseconds retry_max = 300s,
           const std::string& account_file = "",
           std::chrono::milliseconds media_timeout = 30s,
           std::chrono::milliseconds ring_timeout = 30s, bool auto_answer = false,
           const std::string& display_name = "") {
        framework::UdpSocket probe(AF_INET);
        probe.bind(0);
        const uint16_t port = bound_port(probe);
        probe = framework::UdpSocket(AF_INET);
        url_ = "sip:alice@127.0.0.1:" + std::to_string(port);

        sip::client::Config config;
        config.from = "sip:alice@127.0.0.1";
        config.registrar = peer.uri("alice");
        config.local_url = url_;
        config.audio_device = "null";
        config.register_retry_ms = static_cast<int>(retry.count());
        config.register_retry_max_ms = static_cast<int>(retry_max.count());
        config.media_timeout = media_timeout;
        config.ring_timeout = ring_timeout;
        config.auto_answer = auto_answer;
        config.account_file = account_file;
        config.display_name = display_name;
        if (!account_file.empty()) config.from = "sip:127.0.0.1";  // no user yet
        if (!account_file.empty()) config.registrar = "sip:127.0.0.1:" + peer.uri("x").substr(peer.uri("x").rfind(':') + 1);
        if (!password.empty()) {
            config.username = "alice";
            config.password = password;
        }
        CHECK(::pipe(in_) == 0 && ::pipe(out_) == 0 && ::pipe(stop_) == 0);
        thread_ = std::thread([this, config] {
            sip::client::SipClient client(config);
            result_ = client.control(in_[0], out_[1], stop_[0]);
            returned_ = true;
        });
    }
    ~Client() {
        close_input();
        thread_.join();
        for (int fd : {in_[0], out_[0], out_[1], stop_[0], stop_[1]})
            if (fd >= 0) ::close(fd);
    }
    const std::string& url() const { return url_; }
    void send(const std::string& line) { write_raw(line + "\n"); }
    void write_raw(const std::string& data) {
        CHECK(::write(in_[1], data.data(), data.size()) ==
              static_cast<ssize_t>(data.size()));
    }
    void close_input() {
        if (in_[1] >= 0) ::close(in_[1]);
        in_[1] = -1;
    }
    void stop_signal() { CHECK(::write(stop_[1], "x", 1) == 1); }
    void stop_reading() {
        ::close(out_[0]);
        out_[0] = -1;
    }
    // The next event line, or "(none)" after `limit`.
    std::string event(std::chrono::milliseconds limit = 4s) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        for (;;) {
            const auto nl = pending_.find('\n');
            if (nl != std::string::npos) {
                const std::string line = pending_.substr(0, nl);
                pending_.erase(0, nl + 1);
                return line;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            pollfd p{out_[0], POLLIN, 0};
            if (left.count() <= 0 || ::poll(&p, 1, static_cast<int>(left.count())) <= 0)
                return "(none)";
            char buf[1024];
            const ssize_t n = ::read(out_[0], buf, sizeof(buf));
            if (n <= 0) return "(closed)";
            pending_.append(buf, static_cast<std::size_t>(n));
        }
    }
    // True once control() has returned.
    bool finished(std::chrono::milliseconds limit = 5s) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        while (!returned_ && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(20ms);
        return returned_;
    }
    bool result() const { return result_; }

private:
    int in_[2] = {-1, -1};
    int out_[2] = {-1, -1};
    int stop_[2] = {-1, -1};
    std::string url_;
    std::string pending_;
    std::atomic<bool> returned_{false};
    std::atomic<bool> result_{false};
    std::thread thread_;
};

void connect(Client& client, Peer& peer) {
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "RINGING");
    CHECK_EQ(client.event(), "CONNECTED");
    CHECK(peer.wait_seen("ACK "));
}

void test_register_and_quit() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("QUIT");
    CHECK(client.finished());
    CHECK(client.result());
}

void test_register_failed() {
    Script script;
    script.register_status = "403 Forbidden";
    Peer peer(script);
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTER_FAILED 403");
    client.send("QUIT");
    CHECK(client.finished());
}

// A failed registration is retried, waiting twice as long each time.
void test_register_retried() {
    Script script;
    script.register_status = "500 Server Error";
    script.register_failures = 3;
    Peer peer(script);
    Client client(peer, "", 300ms, 10s);
    CHECK_EQ(client.event(), "REGISTER_FAILED 500");
    const auto first = std::chrono::steady_clock::now();
    CHECK_EQ(client.event(), "REGISTER_FAILED 500");
    const auto second = std::chrono::steady_clock::now();
    CHECK_EQ(client.event(), "REGISTER_FAILED 500");
    const auto third = std::chrono::steady_clock::now();
    CHECK_EQ(client.event(), "REGISTERED");
    const auto fourth = std::chrono::steady_clock::now();
    CHECK(second - first >= 250ms);  // 300
    CHECK(third - second >= 550ms);  // 600
    CHECK(fourth - third >= 1100ms);  // 1200
    CHECK_EQ(client.event(500ms), "(none)");
    CHECK(peer.seen("REGISTER") == 4);
}

void test_register_retry_is_capped() {
    Script script;
    script.register_status = "500 Server Error";
    Peer peer(script);
    Client client(peer, "", 100ms, 200ms);
    std::this_thread::sleep_for(1500ms);
    // 0, 100, 300, 500 ... 1500: uncapped doubling would give only 4
    CHECK(peer.seen("REGISTER") >= 6);
    CHECK(peer.seen("REGISTER") <= 10);
}

// Refused credentials or account: retrying fast could get the address banned.
void test_register_refused_waits_longest() {
    Script script;
    script.register_status = "403 Forbidden";
    Peer peer(script);
    Client client(peer, "", 100ms, 2s);
    CHECK_EQ(client.event(), "REGISTER_FAILED 403");
    CHECK_EQ(client.event(1500ms), "(none)");
    CHECK(peer.seen("REGISTER") == 1);
    CHECK_EQ(client.event(), "REGISTER_FAILED 403");
    client.send("QUIT");
    CHECK(client.finished(1s));  // not held up by the pending retry
}

void test_call_hangup_and_call_again() {
    Peer peer;
    Client client(peer);
    connect(client, peer);
    CHECK_EQ(client.event(300ms), "(none)");  // stays up until told otherwise
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
    CHECK(peer.seen("BYE") == 1);

    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "RINGING");
    CHECK_EQ(client.event(), "CONNECTED");
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
    CHECK(peer.seen("BYE") == 2);
}

void test_cancel_while_ringing() {
    Script script;
    script.invite_status = "";
    Peer peer(script);
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "RINGING");
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED cancelled");
    CHECK(peer.seen("CANCEL") == 1);
}

void test_cancel_silent_peer() {
    Script script;
    script.silent_invite = true;
    Peer peer(script);
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("CALL " + peer.uri("bob"));
    CHECK(peer.wait_seen("INVITE "));
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED cancelled");
    client.send("QUIT");
    CHECK(client.finished());
}

void test_peer_hangs_up() {
    Peer peer;
    Client client(peer);
    connect(client, peer);
    peer.send_bye();
    CHECK_EQ(client.event(), "ENDED peer hung up");
    CHECK(peer.wait_seen("SIP/2.0 200"));
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ERROR no call");
}

// A hang-up that never arrives: the peer is silent, so the call is ended after the timeout.
void test_no_audio_ends_the_call() {
    Peer peer;
    Client client(peer, "", 5s, 300s, "", 600ms);
    connect(client, peer);
    CHECK_EQ(client.event(150ms), "(none)");           // not at once
    CHECK_EQ(client.event(3s), "ENDED no audio from peer");
    CHECK(peer.wait_seen("BYE "));                     // the peer is told
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ERROR no call");
    client.send("CALL " + peer.uri("bob"));            // and the line is free again
    CHECK_EQ(client.event(), "RINGING");
}

// Audio keeps the call up, for longer than the timeout, and silence afterwards ends it.
void test_audio_keeps_the_call_up() {
    Peer peer;
    Client client(peer, "", 5s, 300s, "", 600ms);
    connect(client, peer);
    for (int i = 0; i < 12; ++i) {                     // 1.2 s of packets, twice the timeout
        peer.send_rtp(5);
        CHECK_EQ(client.event(100ms), "(none)");
    }
    CHECK(peer.seen("BYE") == 0);
    CHECK_EQ(client.event(3s), "ENDED no audio from peer");
}

void test_media_timeout_off() {
    Peer peer;
    Client client(peer, "", 5s, 300s, "", 0ms);
    connect(client, peer);
    CHECK_EQ(client.event(1500ms), "(none)");           // 0 = never
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
}

void test_call_refused() {
    Script script;
    script.invite_status = "486 Busy Here";
    Peer peer(script);
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "RINGING");
    CHECK_EQ(client.event(), "ENDED 486 Busy Here");
}

void test_challenged_call() {
    Script script;
    script.challenge_invite = true;
    Peer peer(script);
    Client client(peer, "secret");
    connect(client, peer);
    CHECK(peer.seen("INVITE") == 2);
}

// A directory for one test's account file.
struct AccountDir {
    AccountDir() {
        char name[] = "/tmp/account_XXXXXX";
        CHECK(::mkdtemp(name) != nullptr);
        dir = name;
        file = dir + "/account.lua";
    }
    ~AccountDir() {
        ::unlink(file.c_str());
        ::rmdir(dir.c_str());
    }
    std::map<std::string, std::string> saved() const {
        framework::LuaConfig lua;
        if (!lua.load_file(file)) return {{"error", lua.error()}};
        return lua.string_table("account");
    }
    void save(const std::string& user, const std::string& password) const {
        CHECK(framework::lua_file::write_table(file, "account",
                                               {{"username", user}, {"password", password}}));
    }
    std::string dir, file;
};

using Account = std::map<std::string, std::string>;

Script needs_login() {
    Script script;
    script.password = "right pass";
    return script;
}

void test_first_account() {
    AccountDir account;
    Peer peer(needs_login());
    Client client(peer, "", 200ms, 400ms, account.file);
    CHECK_EQ(client.event(), "NEED_ACCOUNT");
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "ERROR no account");
    CHECK_EQ(client.event(700ms), "(none)");
    CHECK(peer.seen("REGISTER") == 0);

    // a wrong one is not kept, and not retried
    client.send("ACCOUNT carol wrong");
    CHECK_EQ(client.event(), "REGISTER_FAILED 401");
    CHECK_EQ(client.event(), "NEED_ACCOUNT");
    const int sent = peer.seen("REGISTER");
    CHECK_EQ(client.event(700ms), "(none)");
    CHECK(peer.seen("REGISTER") == sent);
    CHECK(::access(account.file.c_str(), F_OK) != 0);

    client.send("ACCOUNT carol right pass");
    CHECK_EQ(client.event(), "REGISTERED");
    CHECK(account.saved() == (Account{{"username", "carol"}, {"password", "right pass"}}));
    CHECK(peer.registered_from().find("sip:carol@127.0.0.1") != std::string::npos);
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "RINGING");
    CHECK_EQ(client.event(), "CONNECTED");
    const int registers = peer.seen("REGISTER");
    client.send("ACCOUNT dave right pass");
    CHECK_EQ(client.event(), "ERROR cannot change the account during a call");
    CHECK_EQ(client.event(400ms), "(none)");
    CHECK(peer.seen("REGISTER") == registers);  // nothing was sent
    CHECK(account.saved().at("username") == "carol");
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
}

void test_saved_account() {
    AccountDir account;
    account.save("erin", "right pass");
    Peer peer(needs_login());
    Client client(peer, "", 200ms, 400ms, account.file);
    CHECK_EQ(client.event(), "REGISTERED");
    CHECK(peer.registered_from().find("sip:erin@") != std::string::npos);

    // a mistake when changing it: report it, keep the old one and go back to it
    client.send("ACCOUNT frank wrong");
    CHECK_EQ(client.event(), "REGISTER_FAILED 401");
    CHECK_EQ(client.event(), "REGISTERED");
    CHECK(account.saved().at("username") == "erin");
    CHECK(peer.registered_from().find("sip:erin@") != std::string::npos);

    // changing to another good one
    client.send("ACCOUNT grace right pass");
    CHECK_EQ(client.event(), "REGISTERED");
    CHECK(account.saved().at("username") == "grace");
    CHECK(peer.registered_from().find("sip:grace@") != std::string::npos);
}

const char* const kEnrol = "ENROL 10000000a1b2c3d4 sipPass123 listPass456 Front desk";

Script needs(const std::string& password) {
    Script script;
    script.password = password;
    return script;
}

// A new device: its logins and name are saved together, once registered.
void test_enrolled_device() {
    AccountDir account;
    Peer peer(needs("sipPass123"));
    {
        Client client(peer, "", 200ms, 400ms, account.file);
        CHECK_EQ(client.event(), "NEED_ACCOUNT");
        client.send("CONFIRMED");
        CHECK_EQ(client.event(), "ERROR no device to confirm");
        client.send(kEnrol);
        CHECK_EQ(client.event(), "REGISTERED");
        CHECK_EQ(client.event(), "DEVICE listPass456 sipPass123 Front desk");
        CHECK(account.saved() == (Account{{"username", "10000000a1b2c3d4"},
                                          {"password", "sipPass123"},
                                          {"list_password", "listPass456"},
                                          {"name", "Front desk"},
                                          {"confirmed", "no"}}));
    }
    {  // power cut before the server was told: it must still be possible
        Client client(peer, "", 200ms, 400ms, account.file);
        CHECK_EQ(client.event(), "DEVICE listPass456 sipPass123 Front desk");
        CHECK_EQ(client.event(), "REGISTERED");
        client.send("CONFIRMED");
        CHECK_EQ(client.event(), "DEVICE listPass456 - Front desk");
        CHECK(account.saved().at("confirmed") == "yes");
        CHECK(account.saved().at("password") == "sipPass123");
    }
    Client client(peer, "", 200ms, 400ms, account.file);
    // confirmed: the SIP password is not sent out again
    CHECK_EQ(client.event(), "DEVICE listPass456 - Front desk");
    CHECK_EQ(client.event(), "REGISTERED");

    // a refused new enrolment keeps the old device
    client.send("ENROL 10000000a1b2c3d4 wrongPass9 otherList9 Hall");
    CHECK_EQ(client.event(), "REGISTER_FAILED 401");
    CHECK_EQ(client.event(), "REGISTERED");
    CHECK(account.saved().at("name") == "Front desk");
    CHECK(account.saved().at("list_password") == "listPass456");

    // an account set by hand is not a device any more
    Peer other(needs_login());
    Client by_hand(other, "", 200ms, 400ms, account.file);
    CHECK_EQ(by_hand.event(), "DEVICE listPass456 - Front desk");
    CHECK_EQ(by_hand.event(), "REGISTER_FAILED 401");
    by_hand.send("ACCOUNT carol right pass");
    CHECK_EQ(by_hand.event(), "REGISTERED");
    CHECK(account.saved() == (Account{{"username", "carol"}, {"password", "right pass"}}));
    by_hand.send("CONFIRMED");
    CHECK_EQ(by_hand.event(), "ERROR no device to confirm");
}

// The callee's phone shows the device's name, not its serial number.
void test_caller_name() {
    AccountDir account;
    Peer peer(needs("sipPass123"));
    Client client(peer, "", 200ms, 400ms, account.file);
    CHECK_EQ(client.event(), "NEED_ACCOUNT");
    client.send(kEnrol);  // name "Front desk"
    CHECK_EQ(client.event(), "REGISTERED");
    CHECK_EQ(client.event(), "DEVICE listPass456 sipPass123 Front desk");
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "RINGING");
    CHECK_EQ(client.event(), "CONNECTED");
    const std::string from = peer.invite_from();
    // (Sofia writes the header without a space before the "<")
    CHECK_EQ(from.substr(0, 34), "\"Front desk\"<sip:10000000a1b2c3d4@");
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
}

// An account set by hand has no device name: the From header stays as it was.
void test_no_caller_name_without_a_device() {
    Peer peer;
    Client client(peer);
    connect(client, peer);
    CHECK(peer.invite_from().find('"') == std::string::npos);
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
}

// display_name in the config names an account set by hand; an enrolled device keeps its own.
void test_caller_name_from_config() {
    Peer peer;
    Client client(peer, "", 5s, 300s, "", 30s, 30s, false, "Front \"desk\"");
    connect(client, peer);
    // (Sofia writes the header without a space before the "<"; the quotes are dropped)
    CHECK_EQ(peer.invite_from().substr(0, 14), "\"Front desk\"<s");
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");

    AccountDir account;
    Peer enrolling(needs("sipPass123"));
    Client device(enrolling, "", 200ms, 400ms, account.file, 30s, 30s, false, "Config name");
    CHECK_EQ(device.event(), "NEED_ACCOUNT");
    device.send(kEnrol);  // name "Front desk"
    CHECK_EQ(device.event(), "REGISTERED");
    CHECK_EQ(device.event(), "DEVICE listPass456 sipPass123 Front desk");
    device.send("CALL " + enrolling.uri("bob"));
    CHECK_EQ(device.event(), "RINGING");
    CHECK_EQ(device.event(), "CONNECTED");
    CHECK_EQ(enrolling.invite_from().substr(0, 12), "\"Front desk\"");
    device.send("HANGUP");
    CHECK_EQ(device.event(), "ENDED hung up");
}

void test_unusable_account_file() {
    AccountDir account;
    if (std::FILE* f = std::fopen(account.file.c_str(), "w")) {
        std::fputs("return { account = {", f);
        std::fclose(f);
    }
    Peer peer(needs_login());
    Client client(peer, "", 200ms, 400ms, account.file);
    CHECK_EQ(client.event(), "NEED_ACCOUNT");
}

// Even with every SIP message logged, the password stays out of the log.
void test_account_password_not_logged() {
    const auto previous = logging::get_level("sip");
    logging::set_level("sip", logging::Level::Debug);
    char path[] = "/tmp/account_log_XXXXXX";
    const int file = ::mkstemp(path);
    std::fflush(stderr);
    const int saved = ::dup(STDERR_FILENO);
    ::dup2(file, STDERR_FILENO);
    {
        AccountDir account;
        Peer peer(needs_login());
        Client client(peer, "", 200ms, 400ms, account.file);
        CHECK_EQ(client.event(), "NEED_ACCOUNT");
        client.send("ACCOUNT carol wrong-secret");
        CHECK_EQ(client.event(), "REGISTER_FAILED 401");
        CHECK_EQ(client.event(), "NEED_ACCOUNT");
        client.send("ACCOUNT carol right pass");
        CHECK_EQ(client.event(), "REGISTERED");
        client.send("ACCOUNT bad@user another-secret");  // rejected line
        CHECK_EQ(client.event(), "ERROR unknown command");
        client.send("ENROL carol enrolSecret1 listSecret2 Hall");
        CHECK_EQ(client.event(), "REGISTER_FAILED 401");
    }
    std::fflush(stderr);
    ::dup2(saved, STDERR_FILENO);
    ::close(saved);
    std::string log;
    ::lseek(file, 0, SEEK_SET);
    char buf[4096];
    for (ssize_t n; (n = ::read(file, buf, sizeof(buf))) > 0;)
        log.append(buf, static_cast<std::size_t>(n));
    ::close(file);
    ::unlink(path);
    logging::set_level("sip", previous);
    CHECK(log.find("SIP OUT text=REGISTER") != std::string::npos);  // it was logging
    for (const char* secret : {"right pass", "wrong-secret", "another-secret",
                               "enrolSecret1", "listSecret2"})
        CHECK(log.find(secret) == std::string::npos);
}

void test_account_without_a_file() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("ACCOUNT carol secret");
    CHECK_EQ(client.event(), "ERROR no account file configured");
}

void test_bad_commands() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ERROR no call");
    client.send("DANCE");
    CHECK_EQ(client.event(), "ERROR unknown command");
    client.send(std::string(2000, 'x'));
    CHECK_EQ(client.event(), "ERROR line too long");
    // a command split across writes, then a second CALL while one is up
    client.write_raw("CAL");
    std::this_thread::sleep_for(100ms);
    client.write_raw("L " + peer.uri("bob") + "\n");
    CHECK_EQ(client.event(), "RINGING");
    CHECK_EQ(client.event(), "CONNECTED");
    client.send("CALL " + peer.uri("carol"));
    CHECK_EQ(client.event(), "ERROR already in a call");
    CHECK(peer.seen("INVITE") == 1);
}

// An INVITE with no offer cannot be answered: no event, no ringing.
void test_incoming_without_offer_is_refused() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url());
    CHECK(peer.wait_seen("SIP/2.0 488"));
    CHECK_EQ(client.event(300ms), "(none)");
}

const char* const kCaller = "INCOMING sip:carol@127.0.0.1 Carol";

void test_incoming_answered() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    client.send("ANSWER");
    CHECK_EQ(client.event(), "ERROR no incoming call");
    client.send("DECLINE");
    CHECK_EQ(client.event(), "ERROR no incoming call");

    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    CHECK(peer.wait_seen("SIP/2.0 180"));
    CHECK(!peer.wait_seen("SIP/2.0 200 OK", 200ms));  // nobody has answered yet
    client.send("CALL " + peer.uri("bob"));
    CHECK_EQ(client.event(), "ERROR already in a call");

    client.send("ANSWER");
    CHECK_EQ(client.event(), "CONNECTED");
    CHECK(peer.wait_seen("SIP/2.0 200"));
    int packets = 0;
    for (int i = 0; i < 40 && packets == 0; ++i) {
        std::this_thread::sleep_for(50ms);
        packets += peer.rtp_received();
    }
    CHECK(packets > 0);  // the media goes to the caller's port
    client.send("ANSWER");
    CHECK_EQ(client.event(), "ERROR no incoming call");

    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
    CHECK(peer.wait_seen("BYE "));
    // and the next call works as the first did
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(300ms), "(none)");  // same Call-ID, the old dialog: not a new call
}

void test_incoming_declined() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    client.send("DECLINE");
    CHECK_EQ(client.event(), "ENDED declined");
    CHECK(peer.wait_seen("SIP/2.0 486"));
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ERROR no call");
}

void test_incoming_hangup_while_ringing_declines() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true);
    CHECK_EQ(client.event(), "INCOMING sip:carol@127.0.0.1");  // no name
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED declined");
    CHECK(peer.wait_seen("SIP/2.0 486"));
}

// One call at a time: a second INVITE is busy, the first goes on ringing.
void test_second_incoming_call_is_busy() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    peer.send_invite(client.url(), true, "Dave", "incoming-2");
    CHECK(peer.wait_seen("SIP/2.0 486"));
    CHECK_EQ(client.event(300ms), "(none)");  // no second INCOMING
    client.send("ANSWER");
    CHECK_EQ(client.event(), "CONNECTED");
    peer.send_invite(client.url(), true, "Erin", "incoming-3");  // during the call
    CHECK(peer.seen("SIP/2.0 486") >= 1);
    for (int i = 0; i < 40 && peer.seen("SIP/2.0 486") < 2; ++i) std::this_thread::sleep_for(50ms);
    CHECK(peer.seen("SIP/2.0 486") == 2);
    CHECK_EQ(client.event(200ms), "(none)");
}

void test_incoming_not_answered() {
    Peer peer;
    Client client(peer, "", 5s, 300s, "", 30s, 500ms);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    CHECK_EQ(client.event(100ms), "(none)");
    CHECK_EQ(client.event(2s), "ENDED not answered");
    CHECK(peer.wait_seen("SIP/2.0 480"));
}

void test_caller_cancels() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    peer.send_cancel();
    CHECK_EQ(client.event(), "ENDED caller cancelled");
    CHECK(peer.wait_seen("SIP/2.0 487"));
    client.send("ANSWER");
    CHECK_EQ(client.event(), "ERROR no incoming call");
}

void test_caller_hangs_up() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    client.send("ANSWER");
    CHECK_EQ(client.event(), "CONNECTED");
    CHECK(peer.wait_seen("SIP/2.0 200"));
    std::this_thread::sleep_for(100ms);  // the ACK
    peer.send_bye_to_client();
    CHECK_EQ(client.event(), "ENDED peer hung up");
}

void test_auto_answer() {
    Peer peer;
    Client client(peer, "", 5s, 300s, "", 30s, 30s, true);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    CHECK_EQ(client.event(), "CONNECTED");  // no command
    CHECK(peer.wait_seen("SIP/2.0 200"));
    client.send("HANGUP");
    CHECK_EQ(client.event(), "ENDED hung up");
}

void test_quit_while_ringing() {
    Peer peer;
    Client client(peer);
    CHECK_EQ(client.event(), "REGISTERED");
    peer.send_invite(client.url(), true, "Carol");
    CHECK_EQ(client.event(), kCaller);
    client.send("QUIT");
    CHECK_EQ(client.event(), "ENDED declined");
    CHECK(peer.wait_seen("SIP/2.0 486"));
    CHECK(client.finished());
}

// The three ways to leave a call that is up.
void test_quit_during_call(const std::string& how) {
    Peer peer;
    Client client(peer);
    connect(client, peer);
    if (how == "quit") client.send("QUIT");
    if (how == "eof") client.close_input();
    if (how == "signal") client.stop_signal();
    CHECK(client.finished());
    CHECK(client.result());
    CHECK(peer.seen("BYE") == 1);
}

// Nobody reads the events: do not stay in a call nobody can end.
void test_reader_gone() {
    Peer peer;
    Client client(peer);
    connect(client, peer);
    client.stop_reading();
    client.send("DANCE");  // forces a write
    CHECK(client.finished());
    CHECK(!client.result());
    CHECK(peer.seen("BYE") == 1);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // keep failures if a test hangs
    test_register_and_quit();
    test_register_failed();
    test_register_retried();
    test_register_retry_is_capped();
    test_register_refused_waits_longest();
    test_call_hangup_and_call_again();
    test_cancel_while_ringing();
    test_cancel_silent_peer();
    test_peer_hangs_up();
    test_no_audio_ends_the_call();
    test_audio_keeps_the_call_up();
    test_media_timeout_off();
    test_caller_name();
    test_no_caller_name_without_a_device();
    test_call_refused();
    test_challenged_call();
    test_first_account();
    test_saved_account();
    test_enrolled_device();
    test_caller_name_from_config();
    test_unusable_account_file();
    test_account_without_a_file();
    test_account_password_not_logged();
    test_bad_commands();
    test_incoming_without_offer_is_refused();
    test_incoming_answered();
    test_incoming_declined();
    test_incoming_hangup_while_ringing_declines();
    test_second_incoming_call_is_busy();
    test_incoming_not_answered();
    test_caller_cancels();
    test_caller_hangs_up();
    test_auto_answer();
    test_quit_while_ringing();
    test_quit_during_call("quit");
    test_quit_during_call("eof");
    test_quit_during_call("signal");
    test_reader_gone();
    if (failures == 0) std::printf("control mode: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
