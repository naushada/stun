#include "crypto.h"
#include "local_addr.h"
#include "log.h"
#include "sip_client.h"
#include "udp_socket.h"

#include <arpa/inet.h>
#include <signal.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_construct_destroy() {
    sip::client::Config config;
    config.from = "sip:alice@127.0.0.1";
    config.registrar = "sip:127.0.0.1";  // loopback: exercises host auto-derivation

    {
        sip::client::SipClient client(std::move(config));
        CHECK(client.valid());
    }
    // destroyed cleanly
}

// Loopback: a caller places a call with an SDP offer, a callee answers it with
// an SDP answer, and the caller releases with BYE. Sofia-SIP binds each su_root
// to one thread, so each client is constructed and driven in the same thread.
// Two distinct ephemeral UDP ports, chosen while both sockets are still bound
// (avoids fixed-port collisions with other processes).
std::pair<uint16_t, uint16_t> ephemeral_ports() {
    framework::UdpSocket a(AF_INET);
    framework::UdpSocket b(AF_INET);
    if (!a.bind(0) || !b.bind(0)) return {0, 0};
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (!a.local_address(reinterpret_cast<sockaddr*>(&addr), &len)) return {0, 0};
    const uint16_t p1 = ntohs(addr.sin_port);
    len = sizeof(addr);
    if (!b.local_address(reinterpret_cast<sockaddr*>(&addr), &len)) return {0, 0};
    return {p1, ntohs(addr.sin_port)};
}

void test_answer_incoming_call() {
    const auto [caller_port, callee_port] = ephemeral_ports();
    CHECK(caller_port != 0 && callee_port != 0 && caller_port != callee_port);
    if (caller_port == 0 || callee_port == 0) return;

    bool answered = false;
    std::thread callee_thread([&]() {
        sip::client::Config callee_cfg;
        callee_cfg.from = "sip:bob@127.0.0.1";
        callee_cfg.local_url = "sip:bob@127.0.0.1:" + std::to_string(callee_port);

        sip::client::SipClient callee(std::move(callee_cfg));
        if (!callee.valid()) return;
        answered = callee.answer(std::chrono::seconds(15));
    });

    // Let the callee bind and enter its wait before the caller dials.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    sip::client::Config caller_cfg;
    caller_cfg.from = "sip:alice@127.0.0.1";
    caller_cfg.local_url = "sip:alice@127.0.0.1:" + std::to_string(caller_port);

    caller_cfg.call_duration = std::chrono::seconds(1);

    sip::client::SipClient caller(std::move(caller_cfg));
    CHECK(caller.valid());

    const auto started = std::chrono::steady_clock::now();
    bool placed = caller.call("sip:bob@127.0.0.1:" + std::to_string(callee_port));
    // The call is held for call_duration before BYE.
    CHECK(std::chrono::steady_clock::now() - started >= std::chrono::seconds(1));

    callee_thread.join();

    CHECK(placed);
    CHECK(answered);
}

// Value of a header, by full or compact name ("From" / "f"), or "".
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

// Value of a digest parameter (quoted or bare) in an Authorization header.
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

std::string md5_hex(const std::string& s) {
    return framework::hex_encode(framework::md5(s));
}

// A registrar/proxy that challenges every request lacking valid digest
// credentials for alice/secret, then answers `final_status`.
class FakeServer {
public:
    FakeServer(int challenge_status, std::string final_status)
        : challenge_(challenge_status), final_(std::move(final_status)), sock_(AF_INET) {
        sock_.bind(0);
        sockaddr_in addr{};
        socklen_t len = sizeof(addr);
        sock_.local_address(reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        timeval tv{0, 100000};
        ::setsockopt(sock_.fd(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        thread_ = std::thread([this] { run(); });
    }
    ~FakeServer() { stop(); }
    void stop() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }
    uint16_t port() const { return port_; }
    std::string uri(const std::string& user) const {
        return "sip:" + user + "@127.0.0.1:" + std::to_string(port_);
    }

    // Read these only after stop().
    int challenged = 0;
    int accepted = 0;
    std::string from;  // From header of the last request

private:
    void run() {
        char buf[8192];
        while (!stop_) {
            sockaddr_in peer{};
            socklen_t plen = sizeof(peer);
            const ssize_t n = sock_.receive_from(reinterpret_cast<sockaddr*>(&peer), &plen,
                                                 buf, sizeof(buf));
            if (n <= 0) continue;
            const std::string req(buf, static_cast<std::size_t>(n));
            const std::string method = req.substr(0, req.find(' '));
            if (method == "ACK" || method == "SIP/2.0") continue;
            from = header(req, "From", "f");

            const bool proxy = challenge_ == 407;
            const std::string auth =
                header(req, proxy ? "Proxy-Authorization" : "Authorization", "");
            const std::string ha1 = md5_hex("alice:test.realm:secret");
            const std::string ha2 = md5_hex(method + ":" + param(auth, "uri"));
            const bool ok = !auth.empty() && param(auth, "username") == "alice" &&
                            param(auth, "response") == md5_hex(ha1 + ":abc123:" + ha2);

            std::string status = final_;
            std::string extra;
            if (ok) {
                ++accepted;
            } else {
                ++challenged;
                status = proxy ? "407 Proxy Authentication Required" : "401 Unauthorized";
                extra = std::string(proxy ? "Proxy-Authenticate" : "WWW-Authenticate") +
                        ": Digest realm=\"test.realm\", nonce=\"abc123\"\r\n";
            }
            const std::string reply =
                "SIP/2.0 " + status + "\r\nVia: " + header(req, "Via", "v") +
                "\r\nFrom: " + from + "\r\nTo: " + header(req, "To", "t") +
                ";tag=srv\r\nCall-ID: " + header(req, "Call-ID", "i") +
                "\r\nCSeq: " + header(req, "CSeq", "") + "\r\n" + extra +
                "Content-Length: 0\r\n\r\n";
            sock_.send_to(reinterpret_cast<sockaddr*>(&peer), plen, reply.data(),
                          reply.size());
        }
    }

    int challenge_;
    std::string final_;
    framework::UdpSocket sock_;
    uint16_t port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

sip::client::Config auth_config(const FakeServer& server, const std::string& password) {
    sip::client::Config config;
    config.from = "sip:alice@127.0.0.1";
    config.registrar = server.uri("alice");
    config.local_url = "sip:alice@127.0.0.1:" + std::to_string(ephemeral_ports().first);
    config.username = "alice";
    config.password = password;
    return config;
}

void test_register_digest_auth() {
    FakeServer server(401, "200 OK");
    {
        sip::client::SipClient client(auth_config(server, "secret"));
        CHECK(client.run());
    }
    server.stop();
    CHECK(server.challenged >= 1);
    CHECK(server.accepted >= 1);
}

// A wrong password must fail after one authenticated attempt, not loop.
void test_register_wrong_password() {
    FakeServer server(401, "200 OK");
    {
        sip::client::SipClient client(auth_config(server, "wrong"));
        CHECK(!client.run());
    }
    server.stop();
    CHECK(server.accepted == 0);
    CHECK(server.challenged == 2);
}

// Everything written to stderr (where the logger goes) while `body` runs.
template <typename Body>
std::string capture_stderr(Body body) {
    char path[] = "/tmp/sip_log_XXXXXX";
    const int file = ::mkstemp(path);
    std::fflush(stderr);
    const int saved = ::dup(STDERR_FILENO);
    ::dup2(file, STDERR_FILENO);
    body();
    std::fflush(stderr);
    ::dup2(saved, STDERR_FILENO);
    ::close(saved);
    std::string out;
    ::lseek(file, 0, SEEK_SET);
    char buf[4096];
    for (ssize_t n; (n = ::read(file, buf, sizeof(buf))) > 0;)
        out.append(buf, static_cast<std::size_t>(n));
    ::close(file);
    ::unlink(path);
    return out;
}

std::string registration_log(bool log_hex) {
    const auto previous = logging::get_level("sip");
    logging::set_level("sip", logging::Level::Debug);
    FakeServer server(401, "200 OK");
    const std::string out = capture_stderr([&] {
        auto config = auth_config(server, "secret");
        config.log_hex = log_hex;
        sip::client::SipClient client(std::move(config));
        CHECK(client.run());
    });
    server.stop();
    logging::set_level("sip", previous);
    return out;
}

std::size_t count(const std::string& text, const std::string& what) {
    std::size_t n = 0;
    for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
    return n;
}

// Both directions are logged as sent on the wire, including our authenticated
// requests, with the digest response masked and no hex by default. Three
// REGISTERs go out: unauthenticated, authenticated, and the unregister at exit.
void test_log_shows_auth_exchange() {
    const std::string log = registration_log(false);
    CHECK(count(log, "SIP OUT text=REGISTER ") == 3);
    CHECK(count(log, "SIP IN text=SIP/2.0 401 ") == 1);
    CHECK(count(log, "SIP IN text=SIP/2.0 200 ") >= 1);
    CHECK(count(log, "Authorization:Digest ") == 2);  // as Sofia writes it
    CHECK(count(log, "response=\\\"***\\\"") == 2);
    CHECK(count(log, "401 challenge: sending credentials") == 1);
    CHECK(count(log, " hex=") == 0);
    CHECK(count(log, "message unavailable") == 0);
}

// log_hex adds the exact bytes, for replay; the readable text stays masked.
void test_log_hex_when_enabled() {
    const std::string log = registration_log(true);
    CHECK(count(log, " hex=5245474953544552") == 3);  // "REGISTER"
    CHECK(count(log, "response=\\\"***\\\"") == 2);
}

// A whole call between two clients: whatever one sends the other receives, so
// every message must appear once as OUT and once as IN, none dropped.
void test_log_has_every_call_message() {
    const auto previous = logging::get_level("sip");
    logging::set_level("sip", logging::Level::Debug);
    const std::string log = capture_stderr([] { test_answer_incoming_call(); });
    logging::set_level("sip", previous);

    for (const char* start : {"INVITE ", "ACK ", "BYE ", "SIP/2.0 200 "}) {
        const std::size_t out = count(log, std::string("SIP OUT text=") + start);
        const std::size_t in = count(log, std::string("SIP IN text=") + start);
        std::printf("log %s: out=%zu in=%zu\n", start, out, in);
        CHECK(out >= 1);
        CHECK(out == in);
    }
    // Sofia's dump lacks the bodies we send; they are marked, and our SDP is
    // logged with the offer and the answer instead.
    CHECK(count(log, "-byte body sent, not in Sofia's dump]") == 2);
    // nothing is done twice: Sofia sends the ACK and answers the BYE itself
    for (auto at = log.find("stack error"); at != std::string::npos; at = log.find("stack error", at + 1))
        std::printf("log: %s\n", log.substr(at, log.find('"', at) - at).c_str());
    CHECK(count(log, "stack error") == 0);
    CHECK(count(log, "SIP OUT text=ACK ") == 1);
    CHECK(count(log, "SIP OUT INVITE target=") == 1);
    CHECK(count(log, "sdp=v=0") == 2);
}

// A MESSAGE received is answered once, by Sofia.
void test_received_message_is_answered_once() {
    const auto [caller_port, callee_port] = ephemeral_ports();
    const std::string target = "sip:bob@127.0.0.1:" + std::to_string(callee_port);
    const auto previous = logging::get_level("sip");
    logging::set_level("sip", logging::Level::Debug);
    const std::string log = capture_stderr([&, caller_port = caller_port] {
        std::thread callee_thread([&] {
            sip::client::Config cfg;
            cfg.from = "sip:bob@127.0.0.1";
            cfg.local_url = target;
            sip::client::SipClient callee(std::move(cfg));
            callee.answer(std::chrono::seconds(2));  // no call comes
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        sip::client::Config cfg;
        cfg.from = "sip:alice@127.0.0.1";
        cfg.local_url = "sip:alice@127.0.0.1:" + std::to_string(caller_port);
        sip::client::SipClient caller(std::move(cfg));
        CHECK(caller.message(target, "hi"));
        callee_thread.join();
    });
    logging::set_level("sip", previous);
    CHECK(count(log, "SIP IN text=MESSAGE ") == 1);
    CHECK(count(log, "SIP OUT text=SIP/2.0 200 ") == 1);
    CHECK(count(log, "stack error") == 0);
}

void test_message_proxy_auth_and_from() {
    FakeServer server(407, "200 OK");
    {
        sip::client::SipClient client(auth_config(server, "secret"));
        CHECK(client.message(server.uri("bob"), "hi"));
    }
    server.stop();
    CHECK(server.accepted == 1);
    CHECK(server.from.find("sip:alice@127.0.0.1") != std::string::npos);
    CHECK(server.from.find("alice@127.0.0.1:") == std::string::npos);  // not the contact
}

void test_invite_proxy_auth_and_from() {
    FakeServer server(407, "486 Busy Here");
    {
        sip::client::SipClient client(auth_config(server, "secret"));
        CHECK(!client.call(server.uri("bob")));
    }
    server.stop();
    CHECK(server.accepted == 1);
    CHECK(server.from.find("sip:alice@127.0.0.1") != std::string::npos);
    CHECK(server.from.find("alice@127.0.0.1:") == std::string::npos);
}

// display_name puts the caller's name in the From header of a plain call (not control mode).
void test_invite_from_has_display_name() {
    FakeServer server(407, "486 Busy Here");
    {
        auto config = auth_config(server, "secret");
        config.display_name = "Front \"desk\"";  // the quotes are dropped
        sip::client::SipClient client(config);
        CHECK(!client.call(server.uri("bob")));
    }
    server.stop();
    // (Sofia writes the header without a space before the "<")
    CHECK(server.from.find("\"Front desk\"<sip:alice@127.0.0.1") != std::string::npos);
}

// A DNS server on port 53 that answers every A query with 127.0.0.1 (AAAA: no answer).
class FakeDns {
public:
    bool start() {
        fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(53);
        if (fd_ < 0 || ::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) return false;
        timeval tv{0, 100000};
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        thread_ = std::thread([this] { serve(); });
        return true;
    }
    ~FakeDns() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (fd_ >= 0) ::close(fd_);
    }
    int queries = 0;

private:
    void serve() {
        unsigned char buf[512];
        while (!stop_) {
            sockaddr_in from{};
            socklen_t len = sizeof from;
            const ssize_t n = ::recvfrom(fd_, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
            if (n < 17) continue;
            ++queries;
            ssize_t q = 12;  // end of the name, then type and class
            while (q < n && buf[q] != 0) q += buf[q] + 1;
            const ssize_t question_end = q + 5;
            if (question_end > n) continue;
            const int type = (buf[q + 1] << 8) | buf[q + 2];
            std::string reply(reinterpret_cast<char*>(buf), static_cast<size_t>(question_end));
            reply[2] = static_cast<char>(0x81);  // response, recursion desired
            reply[3] = static_cast<char>(0x80);  // recursion available, no error
            reply[6] = 0; reply[7] = (type == 1) ? 1 : 0;  // answers
            reply[8] = reply[9] = reply[10] = reply[11] = 0;
            if (type == 1) {
                const unsigned char answer[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 127, 0, 0, 1};
                reply.append(reinterpret_cast<const char*>(answer), sizeof answer);
            }
            ::sendto(fd_, reply.data(), reply.size(), 0, reinterpret_cast<sockaddr*>(&from), len);
        }
    }
    int fd_ = -1;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// resolv_conf: the DNS servers come from the named file, not /etc/resolv.conf. A made-up
// host name resolves only through the file, so the call reaches the server only if it is used.
void test_resolv_conf_option() {
    FakeDns dns;
    if (!dns.start()) {
        std::printf("SKIP resolv_conf: cannot bind UDP port 53 (needs root)\n");
        return;
    }
    const std::string path = "/tmp/sip_client_test_resolv.conf";
    if (FILE* f = std::fopen(path.c_str(), "w")) {
        std::fputs("nameserver 127.0.0.1\n", f);
        std::fclose(f);
    }
    FakeServer server(407, "486 Busy Here");
    {
        auto config = auth_config(server, "secret");
        config.resolv_conf = path;
        sip::client::SipClient client(config);
        CHECK(!client.call("sip:bob@dns-test.invalid:" + std::to_string(server.port())));
    }
    server.stop();
    std::remove(path.c_str());
    CHECK(dns.queries > 0);
    CHECK(server.accepted == 1);
}

// serve() must outlive its calls: exiting after a BYE unregisters the client.
// serve() never returns by design, so it runs in a child process.
void test_serve_survives_calls() {
    const auto [caller_port, serve_port] = ephemeral_ports();
    const std::string target = "sip:alice@127.0.0.1:" + std::to_string(serve_port);

    const pid_t child = ::fork();
    CHECK(child >= 0);
    if (child < 0) return;
    if (child == 0) {
        sip::client::Config cfg;
        cfg.from = "sip:alice@127.0.0.1";
        cfg.registrar = "sip:alice@127.0.0.1:9";  // no registrar needed
        cfg.local_url = target;
        cfg.audio_device = "null";
        sip::client::SipClient server(std::move(cfg));
        server.serve();
        ::_exit(0);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    for (int i = 0; i < 2; ++i) {
        sip::client::Config cfg;
        cfg.from = "sip:bob@127.0.0.1";
        cfg.local_url = "sip:bob@127.0.0.1:" + std::to_string(caller_port);
        cfg.call_duration = std::chrono::milliseconds(200);
        sip::client::SipClient caller(std::move(cfg));
        CHECK(caller.call(target));
        std::this_thread::sleep_for(std::chrono::seconds(1));
        int status = 0;
        const bool alive = ::waitpid(child, &status, WNOHANG) == 0;
        CHECK(alive);
        if (!alive) return;
    }
    ::kill(child, SIGKILL);
    ::waitpid(child, nullptr, 0);
}

void test_interface_ipv4() {
    // A bogus interface has no address.
    CHECK(!sip::client::interface_ipv4("__no_such_interface__").has_value());

    // The loopback interface is named "lo" on Linux and "lo0" on macOS; require
    // at least one to resolve to 127.0.0.1.
    const auto lo = sip::client::interface_ipv4("lo");
    const auto lo0 = sip::client::interface_ipv4("lo0");
    CHECK((lo && *lo == "127.0.0.1") || (lo0 && *lo0 == "127.0.0.1"));
}

void test_local_address_for() {
    // Connecting a UDP socket to loopback and reading getsockname() must yield
    // 127.0.0.1 on every platform.
    const auto ip = sip::client::local_address_for("127.0.0.1", "5060");
    CHECK(ip.has_value());
    if (ip) CHECK(*ip == "127.0.0.1");
}

}  // namespace

int main() {
    test_construct_destroy();
    test_answer_incoming_call();
    test_register_digest_auth();
    test_register_wrong_password();
    test_log_shows_auth_exchange();
    test_log_hex_when_enabled();
    test_log_has_every_call_message();
    test_received_message_is_answered_once();
    test_message_proxy_auth_and_from();
    test_invite_proxy_auth_and_from();
    test_invite_from_has_display_name();
    test_resolv_conf_option();
    test_serve_survives_calls();
    test_interface_ipv4();
    test_local_address_for();

    if (failures == 0) {
        std::printf("All sip client tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
