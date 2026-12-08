// web-bridge: a small web server between a browser and the SIP client.
// See modules/web/README.md. The browser talks HTTP; the SIP client talks the
// line protocol of softphone/SPEC.md section 4 over its stdin and stdout.
//
//   web-bridge [-b address] [-p port] [-t token] [-d web-dir] [-P peers-file] [-S url] [-E url] [-w wifi-helper] [-n serial] [-r seconds] -- client command...
//
//   GET  /          the page (web-dir/index.html)
//   GET  /events    server-sent events: one "data:" line per line the client writes
//   POST /command   one command line for the client (CALL, HANGUP, ANSWER, DECLINE or ACCOUNT)
//   POST /enrol     the activation code (with -E); the bridge does the rest
//   POST /wifi      an answer of the Wi-Fi screen (with -w)
//   GET  /peers     the peers file, if one was given
//
// Not forwarded to the browser: DEVICE lines (they carry a login).

#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <event2/util.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "enrol.h"
#include "wifi.h"

namespace {

constexpr std::size_t kMaxLine = 512;       // the protocol's limit, without the newline
constexpr std::size_t kMaxBody = 1024;
constexpr std::size_t kMaxPage = 1 << 20;
constexpr int kKeepaliveSeconds = 15;
constexpr int kStopSeconds = 5;
constexpr int kFetchSeconds = 10;           // one try at the peer list, in all

struct Config {
    std::string address = "127.0.0.1";
    int port = 8080;
    std::string token;
    std::string web_dir = "/usr/share/stun/web";
    std::string peers_file;
    std::string server;       // URL of the peer list on the server; empty = use peers_file
    std::vector<std::string> wifi;  // the wifi-helper command; empty = no Wi-Fi screen
    std::string enrol;        // URL of the enrolment server (https://name); empty = no enrolment
    std::string serial;       // the device's user name on the server
    int wifi_wait = web::kWifiWaitSeconds;  // seconds before the saved network is used
    int refresh = 30;         // seconds between two fetches
    std::vector<std::string> client;
};

struct Bridge {
    Config config;
    event_base* base = nullptr;
    evhttp* http = nullptr;
    bufferevent* from_client = nullptr;
    bufferevent* to_client = nullptr;
    pid_t child = -1;
    std::set<evhttp_request*> watchers;
    std::string state;  // the last status line, for a browser that connects late
    bool stopping = false;
    int exit_code = 0;
    // the peer list from the server
    std::string list_password;               // from the DEVICE line; never leaves the bridge
    std::string peers_text;                  // the last good list
    std::string peers_status = "no-login";   // ok, no-login, refused, unreachable, bad
    bool fetching = false;
    // enrolment
    web::EnrolFlow flow;
    std::string enrol_view;                  // the last NEED_CODE/ENROLLING line sent to browsers
    // Wi-Fi: the second program, wifi-helper
    web::WifiFlow wifi_flow;
    pid_t wifi_child = -1;
    bufferevent* from_wifi = nullptr;
    bufferevent* to_wifi = nullptr;
    std::string wifi_view;                   // the last view as JSON, for a browser that connects late
    bool wifi_done = true;                   // false while the Wi-Fi screen is up
    unsigned wifi_generation = 0;            // changes with every view: an old countdown does nothing
};

Bridge g;

void log(const std::string& text) { std::fprintf(stderr, "web-bridge: %s\n", text.c_str()); }

bool loopback(const std::string& a) { return a == "127.0.0.1" || a == "::1" || a == "localhost"; }

// Words from the client that make the browser's view of "where are we".
bool is_state(const std::string& line) {
    for (const char* w : {"NEED_ACCOUNT", "REGISTERED", "REGISTER_FAILED", "NEED_CODE", "ENROLLING", "RINGING", "INCOMING", "CONNECTED", "ENDED", "ERROR"})
        if (line.compare(0, std::strlen(w), w) == 0) return true;
    return false;
}

void send_chunk(evhttp_request* req, const std::string& text) {
    evbuffer* out = evbuffer_new();
    evbuffer_add(out, text.data(), text.size());
    evhttp_send_reply_chunk(req, out);
    evbuffer_free(out);
}

void broadcast(const std::string& line) {
    const std::string frame = "data: " + line + "\n\n";
    for (evhttp_request* w : g.watchers) send_chunk(w, frame);
}

// ---- curl: the server side ----------------------------------------------------------
// One curl child process per request. The request (URL, login, body) goes to curl's
// standard input (-K -), never on its command line, where "ps" would show it.

struct CurlOut {
    bool ok = false;           // curl ran and an HTTP answer came back
    int status = 0;
    std::string retry_after;
    std::string body;
    bool too_big = false;
};

using CurlDone = std::function<void(const CurlOut&)>;

struct Curl {
    pid_t pid = -1;
    bufferevent* out = nullptr;
    std::string data;
    CurlDone done;
};

// A value inside curl's config file: no quote, backslash or control byte.
bool config_safe(const std::string& v) {
    for (unsigned char c : v)
        if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') return false;
    return true;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// What curl wrote with -D -: the header block(s), a blank line, the body.
CurlOut parse_curl(const std::string& data, int exit_status) {
    CurlOut r;
    if (data.size() > kMaxPage + 4096) {
        r.too_big = true;
        return r;
    }
    if (!WIFEXITED(exit_status) || WEXITSTATUS(exit_status) != 0) return r;
    std::size_t pos = 0;
    for (;;) {
        if (data.compare(pos, 5, "HTTP/") != 0) return r;
        const std::size_t end = data.find("\r\n\r\n", pos);
        if (end == std::string::npos) return r;
        const std::string block = data.substr(pos, end - pos);
        const std::size_t sp = block.find(' ');
        const int status = sp == std::string::npos ? 0 : std::atoi(block.c_str() + sp + 1);
        pos = end + 4;
        if (status >= 100 && status < 200) continue;  // "100 Continue": the real answer follows
        r.status = status;
        std::istringstream lines(block);
        std::string line;
        while (std::getline(lines, line)) {
            while (!line.empty() && line.back() == '\r') line.pop_back();
            if (lower(line.substr(0, 12)) == "retry-after:") {
                r.retry_after = line.substr(12);
                r.retry_after.erase(0, r.retry_after.find_first_not_of(' '));
            }
        }
        break;
    }
    r.body = data.substr(pos);
    r.ok = r.status != 0 && r.body.size() <= kMaxPage;
    r.too_big = r.body.size() > kMaxPage;
    return r;
}

void curl_read_cb(bufferevent* bev, void* arg) {
    auto* c = static_cast<Curl*>(arg);
    evbuffer* in = bufferevent_get_input(bev);
    const std::size_t n = evbuffer_get_length(in);
    if (c->data.size() + n > kMaxPage + 8192) {  // too much: stop collecting, the result is "too big"
        evbuffer_drain(in, n);
        c->data.assign(kMaxPage + 8193, 'x');
        return;
    }
    const std::size_t old = c->data.size();
    c->data.resize(old + n);
    evbuffer_remove(in, &c->data[old], n);
}

void curl_event_cb(bufferevent* bev, short what, void* arg) {
    if (!(what & (BEV_EVENT_EOF | BEV_EVENT_ERROR))) return;
    auto* c = static_cast<Curl*>(arg);
    int status = 0;
    ::waitpid(c->pid, &status, 0);  // the pipe is closed: curl is ending
    const CurlOut result = parse_curl(c->data, status);
    CurlDone done = std::move(c->done);
    bufferevent_free(bev);
    delete c;
    done(result);
}

// `config` is curl's config file text. `done` is called once, on the event loop.
void run_curl(const std::string& config, CurlDone done) {
    int in[2], out[2];
    if (::pipe(in) != 0) return done(CurlOut{});
    if (::pipe(out) != 0) {
        ::close(in[0]); ::close(in[1]);
        return done(CurlOut{});
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        for (int fd : {in[0], in[1], out[0], out[1]}) ::close(fd);
        return done(CurlOut{});
    }
    if (pid == 0) {
        ::dup2(in[0], 0);
        ::dup2(out[1], 1);
        const int null = ::open("/dev/null", O_WRONLY);
        if (null >= 0) ::dup2(null, 2);
        for (int fd = 3; fd < 64; ++fd) ::close(fd);
        ::execlp("curl", "curl", "-s", "-K", "-", "-D", "-", "--max-time", std::to_string(kFetchSeconds).c_str(),
                 "--connect-timeout", "5", "--proto", "=http,https", nullptr);
        ::_exit(127);
    }
    ::close(in[0]);
    ::close(out[1]);
    (void)!::write(in[1], config.data(), config.size());  // small: fits the pipe
    ::close(in[1]);
    ::fcntl(out[0], F_SETFD, FD_CLOEXEC);
    evutil_make_socket_nonblocking(out[0]);
    auto* c = new Curl;
    c->pid = pid;
    c->done = std::move(done);
    c->out = bufferevent_socket_new(g.base, out[0], BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(c->out, curl_read_cb, nullptr, curl_event_cb, c);
    bufferevent_enable(c->out, EV_READ);
}

// ---- the peer list from the server ------------------------------------------------

void set_peers_status(const char* status) {
    if (g.peers_status == status) return;
    g.peers_status = status;
    log(std::string("peer list: ") + status);
}

// Only "sip:..." lines, and not the device's own entry.
std::string keep_peers(const std::string& body) {
    const std::string own = g.config.serial.empty() ? "" : "sip:" + g.config.serial + "@";
    std::istringstream in(body);
    std::string line, out;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.compare(0, 4, "sip:") != 0) continue;
        if (!own.empty() && line.compare(0, own.size(), own) == 0) continue;
        out += line + "\n";
    }
    return out;
}

void fetch_peers() {
    if (g.config.server.empty() || g.fetching || g.stopping) return;
    if (g.list_password.empty()) return set_peers_status("no-login");
    const std::string& url = g.config.server;
    if ((url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) ||
        !config_safe(url) || !config_safe(g.config.serial) || !config_safe(g.list_password))
        return set_peers_status("bad");
    g.fetching = true;
    run_curl("url = \"" + url + "\"\nuser = \"" + g.config.serial + ":" + g.list_password + "\"\n",
             [](const CurlOut& r) {
                 g.fetching = false;
                 if (r.too_big) {
                     set_peers_status("bad");
                 } else if (!r.ok) {
                     set_peers_status("unreachable");
                 } else if (r.status == 401 || r.status == 403) {
                     set_peers_status("refused");
                 } else if (r.status != 200) {
                     set_peers_status("bad");
                 } else {
                     g.peers_text = keep_peers(r.body);
                     set_peers_status("ok");
                 }
             });
}

void refresh_cb(evutil_socket_t, short, void*) { fetch_peers(); }

// The Raspberry Pi's serial number, when -n is not given.
std::string device_serial() {
    std::ifstream f("/proc/device-tree/serial-number", std::ios::binary);
    std::string text;
    std::getline(f, text, '\0');
    return text;
}

// ---- enrolment -------------------------------------------------------------------
// The browser sends only the activation code (POST /enrol). The bridge talks to the
// enrolment server and gives the logins to the client with ENROL (softphone/ENROLLMENT.md).

// https, or plain http to this machine (tests): the code and the logins go there.
bool enrol_url_allowed(const std::string& url) {
    if (url.compare(0, 8, "https://") == 0) return config_safe(url);
    for (const char* h : {"http://127.0.0.1", "http://localhost", "http://[::1]"}) {
        const std::size_t n = std::strlen(h);
        if (url.compare(0, n, h) == 0 && (url.size() == n || url[n] == ':' || url[n] == '/')) return config_safe(url);
    }
    return false;
}

void enrol_run(const std::vector<web::Step>& steps);

void enrol_publish() {
    std::string view;
    using S = web::EnrolFlow::Status;
    const std::string& why = g.flow.message();
    if (g.flow.status() == S::NeedCode) view = "NEED_CODE" + (why.empty() ? "" : " " + why);
    else if (g.flow.status() == S::Working) view = "ENROLLING" + (why.empty() ? "" : " " + why);
    if (view.empty() || view == g.enrol_view) {
        if (view.empty()) g.enrol_view.clear();
        return;
    }
    g.enrol_view = view;
    if (view.compare(0, 9, "NEED_CODE") == 0 || g.state.empty() || g.state.compare(0, 9, "NEED_CODE") == 0)
        g.state = view;  // for a browser that connects late
    broadcast(view);
}

void enrol_post(const std::string& path, const std::string& body, bool confirming) {
    auto answer = [confirming](const CurlOut& r) {
        const web::ServerResult res = web::from_http(r.ok && !r.too_big, r.status, r.retry_after, r.body,
                                                     g.config.serial, confirming);
        enrol_run(confirming ? g.flow.confirm_result(res) : g.flow.enrol_result(res));
    };
    std::string data;
    for (char c : body) data += c == '"' ? std::string("\\\"") : std::string(1, c);
    if (body.empty() || !config_safe(g.config.enrol)) return answer(CurlOut{});
    run_curl("url = \"" + g.config.enrol + path + "\"\nheader = \"Content-Type: application/json\"\ndata = \"" +
                 data + "\"\n",
             answer);
}

void enrol_step(const web::Step& step) {
    if (g.stopping) return;
    if (!g.wifi_done && step.kind != web::Step::Kind::Send) {  // no network yet: look again in a moment
        enrol_run({web::Step{step.kind, std::chrono::seconds(2), step.text}});
        return;
    }
    switch (step.kind) {
    case web::Step::Kind::Enrol:
        return enrol_post("/enrol", web::enrol_body(g.config.serial, step.text), false);
    case web::Step::Kind::Confirm:
        return enrol_post("/confirm", web::confirm_body(g.config.serial, step.text), true);
    case web::Step::Kind::Send:
        if (g.to_client) bufferevent_write(g.to_client, (step.text + "\n").data(), step.text.size() + 1);
        g.flow.sent(step.text);
        return;
    }
}

void enrol_run(const std::vector<web::Step>& steps) {
    enrol_publish();
    for (const web::Step& step : steps) {
        auto* copy = new web::Step(step);
        timeval after{static_cast<time_t>(step.delay.count()), 0};
        event_base_once(g.base, -1, EV_TIMEOUT,
                        [](evutil_socket_t, short, void* arg) {
                            auto* st = static_cast<web::Step*>(arg);
                            enrol_step(*st);
                            delete st;
                        },
                        copy, &after);
    }
}

// A line from the SIP client, for the flow (it is also forwarded unless it is NEED_ACCOUNT).
void enrol_feed(const std::string& line) {
    if (!g.config.enrol.empty()) enrol_run(g.flow.line(line));
}

// ---- the client process ----------------------------------------------------

void stop_all(int code);

void fetch_peers();
void enrol_feed(const std::string& line);
void enrol_run(const std::vector<web::Step>& steps);

void on_client_line(const std::string& line) {
    if (line.compare(0, 7, "DEVICE ") == 0 || line == "DEVICE") {  // a login: never shown
        std::istringstream in(line);
        std::string word, password;
        in >> word >> password;
        if (!password.empty() && password != g.list_password) {
            g.list_password = password;
            fetch_peers();
        }
        enrol_feed(line);
        return;
    }
    if (line == "NEED_ACCOUNT" && !g.config.enrol.empty()) {  // the page asks for a code instead
        enrol_feed(line);
        return;
    }
    if (is_state(line)) g.state = line;
    broadcast(line);
    enrol_feed(line);
}

void read_cb(bufferevent* bev, void*) {
    evbuffer* in = bufferevent_get_input(bev);
    char* raw;
    std::size_t n;
    while ((raw = evbuffer_readln(in, &n, EVBUFFER_EOL_LF)) != nullptr) {
        std::string line(raw, n);
        std::free(raw);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() <= kMaxLine) on_client_line(line);
    }
    if (evbuffer_get_length(in) > kMaxLine) evbuffer_drain(in, evbuffer_get_length(in));  // no end of line: drop
}

void client_event_cb(bufferevent*, short what, void*) {
    if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR)) {
        log("the SIP client closed its output");
        stop_all(1);
    }
}

// Starts a program with pipes: the bridge writes `to` and reads `from`.
bool spawn(const std::vector<std::string>& args, pid_t& pid, bufferevent*& from, bufferevent*& to,
           bufferevent_data_cb read, bufferevent_event_cb events) {
    int commands[2], out[2];  // bridge writes commands[1]; bridge reads out[0]
    if (::pipe(commands) != 0 || ::pipe(out) != 0) return false;
    pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        ::dup2(commands[0], 0);
        ::dup2(out[1], 1);
        for (int fd : {commands[0], commands[1], out[0], out[1]}) ::close(fd);
        std::vector<char*> argv;
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        std::fprintf(stderr, "web-bridge: cannot start %s: %s\n", argv[0], std::strerror(errno));
        ::_exit(127);
    }
    ::close(commands[0]);
    ::close(out[1]);
    for (int fd : {commands[1], out[0]}) {
        evutil_make_socket_nonblocking(fd);
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    from = bufferevent_socket_new(g.base, out[0], BEV_OPT_CLOSE_ON_FREE);
    to = bufferevent_socket_new(g.base, commands[1], BEV_OPT_CLOSE_ON_FREE);
    if (!from || !to) return false;
    bufferevent_setcb(from, read, nullptr, events, nullptr);
    bufferevent_enable(from, EV_READ);
    bufferevent_enable(to, EV_WRITE);
    return true;
}

bool start_client() {
    return spawn(g.config.client, g.child, g.from_client, g.to_client, read_cb, client_event_cb);
}

// ---- Wi-Fi: the screen's steps are in wifi.cpp; here wifi-helper's pipes and the countdown ----

void wifi_publish();

// A command for the helper. It may hold a password: only its first word is ever logged.
void wifi_send(const std::optional<std::string>& command) {
    if (!command || !g.to_wifi) return;
    log("wifi " + command->substr(0, command->find(' ')));
    bufferevent_write(g.to_wifi, (*command + "\n").data(), command->size() + 1);
}

void wifi_publish() {
    web::WifiView view = g.wifi_flow.view();
    if (view.seconds > 0) view.seconds = g.config.wifi_wait;
    g.wifi_done = view.kind == web::WifiView::Kind::Done;
    const std::string json = web::to_json(view);
    if (json == g.wifi_view) return;
    g.wifi_view = json;
    broadcast("WIFI " + json);
    const unsigned generation = ++g.wifi_generation;
    if (view.kind == web::WifiView::Kind::List && view.seconds > 0) {  // the saved network is used when this runs out
        timeval after{view.seconds, 0};
        event_base_once(g.base, -1, EV_TIMEOUT,
                        [](evutil_socket_t, short, void* arg) {
                            if (g.stopping || g.wifi_generation != static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(arg))) return;
                            wifi_send(g.wifi_flow.expired());
                            wifi_publish();
                        },
                        reinterpret_cast<void*>(static_cast<std::uintptr_t>(generation)), &after);
    }
}

void wifi_read_cb(bufferevent* bev, void*) {
    evbuffer* in = bufferevent_get_input(bev);
    char* raw;
    std::size_t n;
    while ((raw = evbuffer_readln(in, &n, EVBUFFER_EOL_LF)) != nullptr) {
        std::string line(raw, n);
        std::free(raw);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > kMaxLine) continue;
        wifi_send(g.wifi_flow.event(line));
        wifi_publish();
    }
    if (evbuffer_get_length(in) > kMaxLine) evbuffer_drain(in, evbuffer_get_length(in));
}

void wifi_event_cb(bufferevent*, short what, void*) {
    if (!(what & (BEV_EVENT_EOF | BEV_EVENT_ERROR))) return;
    log("wifi-helper closed its output");
    if (g.from_wifi) bufferevent_free(g.from_wifi);
    if (g.to_wifi) bufferevent_free(g.to_wifi);
    g.from_wifi = g.to_wifi = nullptr;
    g.wifi_flow.closed();  // carry on without it
    wifi_publish();
}

bool start_wifi() {
    if (!spawn(g.config.wifi, g.wifi_child, g.from_wifi, g.to_wifi, wifi_read_cb, wifi_event_cb)) return false;
    g.wifi_done = false;
    wifi_send(g.wifi_flow.start());
    wifi_publish();
    return true;
}

// The browser's part: an item chosen, a password, back, or a press while connecting.
// "choose <key>", "password <text>", "cancel", "interrupt". Returns false if it is not one of these.
bool wifi_action(const std::string& body) {
    const std::string word = body.substr(0, body.find(' '));
    const std::string rest = body.size() > word.size() ? body.substr(word.size() + 1) : "";
    if (word == "choose" && !rest.empty()) wifi_send(g.wifi_flow.choose(rest));
    else if (word == "password" && body.size() > 9) wifi_send(g.wifi_flow.password(rest));
    else if (word == "cancel" && body == word) wifi_send(g.wifi_flow.password(std::nullopt));
    else if (word == "interrupt" && body == word) g.wifi_flow.interrupt();
    else return false;
    wifi_publish();
    return true;
}

// End of file to the client first (it hangs up and unregisters), then a stop.
void stop_all(int code) {
    if (g.stopping) return;
    g.stopping = true;
    g.exit_code = code;
    if (g.wifi_child > 0) ::kill(g.wifi_child, SIGTERM);
    if (g.to_client) {
        bufferevent_free(g.to_client);  // closes the client's stdin
        g.to_client = nullptr;
    }
    if (g.child > 0) {
        int status = 0;
        if (::waitpid(g.child, &status, WNOHANG) == g.child) {
            g.child = -1;
            event_base_loopexit(g.base, nullptr);
            return;
        }
        timeval t{kStopSeconds, 0};
        event_base_once(g.base, -1, EV_TIMEOUT, [](evutil_socket_t, short, void*) {
            if (g.child > 0) ::kill(g.child, SIGTERM);
            timeval t2{2, 0};
            event_base_once(g.base, -1, EV_TIMEOUT, [](evutil_socket_t, short, void*) {
                if (g.child > 0) ::kill(g.child, SIGKILL);
                event_base_loopexit(g.base, nullptr);
            }, nullptr, &t2);
        }, nullptr, &t);
    } else {
        event_base_loopexit(g.base, nullptr);
    }
}

void on_child_exit(evutil_socket_t, short, void*) {
    int status = 0;
    if (g.wifi_child > 0 && ::waitpid(g.wifi_child, &status, WNOHANG) == g.wifi_child) g.wifi_child = -1;
    if (g.child > 0 && ::waitpid(g.child, &status, WNOHANG) == g.child) {
        g.child = -1;
        log("the SIP client exited");
        g.stopping = false;  // the client is gone: finish at once
        stop_all(WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1);
        event_base_loopexit(g.base, nullptr);
    }
}

void on_stop_signal(evutil_socket_t, short, void*) { stop_all(0); }

// ---- the web side --------------------------------------------------------------

std::string header(evhttp_request* req, const char* name) {
    const char* v = evhttp_find_header(evhttp_request_get_input_headers(req), name);
    return v ? v : "";
}

std::string host_name(const std::string& host) {  // "localhost:8080" -> "localhost", "[::1]:80" -> "::1"
    if (!host.empty() && host[0] == '[') return host.substr(1, host.find(']') - 1);
    return host.substr(0, host.find(':'));
}

bool same_secret(const std::string& a, const std::string& b) {
    unsigned char diff = a.size() == b.size() ? 0 : 1;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

// A page on another site must not be able to drive the phone: the Host must be
// ours (against DNS rebinding), an Origin must be this site, and with a token the
// right one must be sent. Returns an error status, or 0 if the request is fine.
int refuse(evhttp_request* req, bool needs_token, bool is_post) {
    const std::string host = header(req, "Host");
    if (loopback(g.config.address) && !loopback(host_name(host))) return 403;
    const std::string origin = header(req, "Origin");
    if (!origin.empty() && origin.find("://" + host) == std::string::npos) return 403;
    if (is_post && header(req, "X-Softphone") != "1") return 403;  // forces a preflight for other sites
    if (needs_token && !g.config.token.empty() && !same_secret(header(req, "X-Token"), g.config.token)) return 401;
    return 0;
}

void reply(evhttp_request* req, int code, const char* type, const std::string& body) {
    evkeyvalq* h = evhttp_request_get_output_headers(req);
    evhttp_add_header(h, "Content-Type", type);
    evhttp_add_header(h, "Cache-Control", "no-store");
    evhttp_add_header(h, "X-Content-Type-Options", "nosniff");
    evbuffer* out = evbuffer_new();
    evbuffer_add(out, body.data(), body.size());
    evhttp_send_reply(req, code, code == 200 ? "OK" : (code == 204 ? "No Content" : "Error"), out);
    evbuffer_free(out);
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return out.size() <= kMaxPage;
}

void handle_events(evhttp_request* req) {
    evkeyvalq* h = evhttp_request_get_output_headers(req);
    evhttp_add_header(h, "Content-Type", "text/event-stream");
    evhttp_add_header(h, "Cache-Control", "no-store");
    evhttp_add_header(h, "X-Accel-Buffering", "no");
    evhttp_send_reply_start(req, 200, "OK");
    g.watchers.insert(req);
    evhttp_request_set_on_complete_cb(req, [](evhttp_request* r, void*) { g.watchers.erase(r); }, nullptr);
    send_chunk(req, ": connected\n\n");
    if (!g.wifi_view.empty()) send_chunk(req, "data: WIFI " + g.wifi_view + "\n\n");
    if (!g.state.empty()) send_chunk(req, "data: " + g.state + "\n\n");
}

bool command_ok(const std::string& line) {
    if (line.empty() || line.size() > kMaxLine) return false;
    for (unsigned char c : line)
        if (c < 0x20 || c == 0x7f) return false;  // one line only: no newline, no control byte
    const std::string word = line.substr(0, line.find(' '));
    return word == "HANGUP" || line == "ANSWER" || line == "DECLINE" || (word == "CALL" && line.size() > 5) || (word == "ACCOUNT" && line.size() > 8);
}

void handle_command(evhttp_request* req) {
    evbuffer* in = evhttp_request_get_input_buffer(req);
    if (evbuffer_get_length(in) > kMaxBody) return reply(req, 413, "text/plain", "too long\n");
    std::string line(evbuffer_get_length(in), '\0');
    evbuffer_remove(in, &line[0], line.size());
    if (!command_ok(line) || !g.to_client) return reply(req, 400, "text/plain", "not a command\n");
    const std::string word = line.substr(0, line.find(' '));
    log("command " + word);  // never the rest: it may hold a password
    bufferevent_write(g.to_client, (line + "\n").data(), line.size() + 1);
    reply(req, 204, "text/plain", "");
}

// The browser gives the activation code; everything else stays in the bridge.
void handle_enrol(evhttp_request* req) {
    if (g.config.enrol.empty()) return reply(req, 404, "text/plain", "not found\n");
    evbuffer* in = evhttp_request_get_input_buffer(req);
    if (evbuffer_get_length(in) > 64) return reply(req, 413, "text/plain", "too long\n");
    std::string code(evbuffer_get_length(in), '\0');
    evbuffer_remove(in, &code[0], code.size());
    if (!web::valid_code(code)) return reply(req, 400, "text/plain", "not a code\n");
    if (g.flow.status() != web::EnrolFlow::Status::NeedCode) return reply(req, 409, "text/plain", "no code is asked for\n");
    log("activation code given");  // never the code itself
    enrol_run(g.flow.code(code));
    reply(req, 204, "text/plain", "");
}

// The Wi-Fi screen's answers. The body may hold a password: it is never logged or sent on.
void handle_wifi(evhttp_request* req) {
    if (g.config.wifi.empty()) return reply(req, 404, "text/plain", "not found\n");
    evbuffer* in = evhttp_request_get_input_buffer(req);
    if (evbuffer_get_length(in) > 128) return reply(req, 413, "text/plain", "too long\n");
    std::string body(evbuffer_get_length(in), '\0');
    evbuffer_remove(in, &body[0], body.size());
    for (unsigned char c : body)
        if (c < 0x20 || c == 0x7f) return reply(req, 400, "text/plain", "not an answer\n");
    if (!wifi_action(body)) return reply(req, 400, "text/plain", "not an answer\n");
    reply(req, 204, "text/plain", "");
}

void request_cb(evhttp_request* req, void*) {
    const std::string path = evhttp_uri_get_path(evhttp_request_get_evhttp_uri(req)) ?
                             evhttp_uri_get_path(evhttp_request_get_evhttp_uri(req)) : "";
    const evhttp_cmd_type method = evhttp_request_get_command(req);
    const bool post = method == EVHTTP_REQ_POST;
    if (method != EVHTTP_REQ_GET && !post) return reply(req, 405, "text/plain", "method\n");

    const bool page = path == "/" || path == "/index.html";
    if (int code = refuse(req, !page, post && (path == "/command" || path == "/enrol" || path == "/wifi"))) return reply(req, code, "text/plain", "refused\n");

    if (page && !post) {
        std::string html;
        if (!read_file(g.config.web_dir + "/index.html", html)) return reply(req, 404, "text/plain", "no page\n");
        evhttp_add_header(evhttp_request_get_output_headers(req), "Content-Security-Policy",
                          "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                          "connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
        return reply(req, 200, "text/html; charset=utf-8", html);
    }
    if (path == "/events" && !post) return handle_events(req);
    if (path == "/command" && post) return handle_command(req);
    if (path == "/enrol" && post) return handle_enrol(req);
    if (path == "/wifi" && post) return handle_wifi(req);
    if (path == "/peers" && !post) {
        if (!g.config.server.empty()) {  // from the server: the status says how fresh it is
            evhttp_add_header(evhttp_request_get_output_headers(req), "X-Peers-Status", g.peers_status.c_str());
            return reply(req, 200, "text/plain; charset=utf-8", g.peers_text);
        }
        std::string text;
        if (g.config.peers_file.empty() || !read_file(g.config.peers_file, text)) return reply(req, 404, "text/plain", "no list\n");
        return reply(req, 200, "text/plain; charset=utf-8", text);
    }
    reply(req, 404, "text/plain", "not found\n");
}

void keepalive_cb(evutil_socket_t, short, void*) {
    for (evhttp_request* w : g.watchers) send_chunk(w, ": keepalive\n\n");
}

int usage(int code) {
    std::fprintf(stderr,
                 "usage: web-bridge [-b address] [-p port] [-t token] [-d web-dir] [-P peers-file] [-S url] [-E url] [-w wifi-helper] [-n serial] [-r seconds] -- client command...\n"
                 "  -b  address to listen on (default 127.0.0.1); another address needs a token\n"
                 "  -p  port (default 8080; 0 picks one and prints it)\n"
                 "  -t  token the browser must send (or the environment variable WEB_BRIDGE_TOKEN)\n"
                 "  -S  URL of the peer list on the server (needs curl); the login comes from the client's DEVICE line\n"
                 "  -E  URL of the enrolment server (https://name): the page asks for an activation code, and the\n"
                 "      list is fetched from it unless -S is given\n"
                 "  -w  the wifi-helper command (words split at spaces): the page shows the Wi-Fi screen first\n"
                 "  -W  seconds before the saved network is used (default 15)\n"
                 "  -n  the device's user name on the server (default: the Pi's serial number)\n"
                 "  -r  seconds between two fetches of the list (default 30)\n");
    return code;
}

}  // namespace

int main(int argc, char** argv) {
    if (const char* t = std::getenv("WEB_BRIDGE_TOKEN")) g.config.token = t;
    int c;
    while ((c = ::getopt(argc, argv, "b:p:t:d:P:S:E:w:W:n:r:h")) != -1) {
        switch (c) {
        case 'b': g.config.address = optarg; break;
        case 'p': g.config.port = std::atoi(optarg); break;
        case 't': g.config.token = optarg; break;
        case 'd': g.config.web_dir = optarg; break;
        case 'P': g.config.peers_file = optarg; break;
        case 'S': g.config.server = optarg; break;
        case 'E': g.config.enrol = optarg; break;
        case 'W': g.config.wifi_wait = std::atoi(optarg); break;
        case 'w': {
            std::istringstream words(optarg);
            for (std::string w; words >> w;) g.config.wifi.push_back(w);
            break;
        }
        case 'n': g.config.serial = optarg; break;
        case 'r': g.config.refresh = std::atoi(optarg); break;
        default: return usage(c == 'h' ? 0 : 2);
        }
    }
    for (int i = optind; i < argc; ++i) g.config.client.push_back(argv[i]);
    if (g.config.client.empty() || g.config.port < 0 || g.config.port > 65535 || g.config.refresh < 1 || g.config.wifi_wait < 1) return usage(2);
    while (g.config.enrol.size() > 8 && g.config.enrol.back() == '/') g.config.enrol.pop_back();
    if (!g.config.enrol.empty() && g.config.server.empty()) g.config.server = g.config.enrol + "/device/peers.txt";
    if (!g.config.server.empty() && g.config.serial.empty()) g.config.serial = device_serial();
    if (!g.config.enrol.empty() && (!enrol_url_allowed(g.config.enrol) || !web::valid_serial(g.config.serial))) {
        std::fprintf(stderr, "web-bridge: -E needs an https address and a device serial number (-n)\n");
        return 2;
    }
    if (!loopback(g.config.address) && g.config.token.empty()) {
        std::fprintf(stderr, "web-bridge: listening on %s needs a token (-t or WEB_BRIDGE_TOKEN)\n", g.config.address.c_str());
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);

    g.base = event_base_new();
    g.http = evhttp_new(g.base);
    if (!g.base || !g.http) return 1;
    evhttp_set_allowed_methods(g.http, EVHTTP_REQ_GET | EVHTTP_REQ_POST);
    evhttp_set_max_headers_size(g.http, 8192);
    evhttp_set_max_body_size(g.http, kMaxBody);
    evhttp_set_timeout(g.http, 3600);
    evhttp_set_gencb(g.http, request_cb, nullptr);
    evhttp_bound_socket* socket = evhttp_bind_socket_with_handle(g.http, g.config.address.c_str(), g.config.port);
    if (!socket) {
        std::fprintf(stderr, "web-bridge: cannot listen on %s:%d\n", g.config.address.c_str(), g.config.port);
        return 1;
    }
    sockaddr_storage bound{};
    socklen_t len = sizeof bound;
    int port = g.config.port;
    if (::getsockname(evhttp_bound_socket_get_fd(socket), reinterpret_cast<sockaddr*>(&bound), &len) == 0)
        port = ntohs(bound.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6*>(&bound)->sin6_port
                                                  : reinterpret_cast<sockaddr_in*>(&bound)->sin_port);
    if (!g.config.enrol.empty()) g.wifi_flow = web::WifiFlow::saved_first();  // an enrolled device uses its saved network unasked
    if (!g.config.wifi.empty() && !start_wifi()) {
        std::fprintf(stderr, "web-bridge: cannot start the Wi-Fi helper\n");
        return 1;
    }
    if (!start_client()) {
        std::fprintf(stderr, "web-bridge: cannot start the SIP client\n");
        return 1;
    }
    event* sigchld = evsignal_new(g.base, SIGCHLD, on_child_exit, nullptr);
    event* sigterm = evsignal_new(g.base, SIGTERM, on_stop_signal, nullptr);
    event* sigint = evsignal_new(g.base, SIGINT, on_stop_signal, nullptr);
    event_add(sigchld, nullptr);
    event_add(sigterm, nullptr);
    event_add(sigint, nullptr);
    timeval every{kKeepaliveSeconds, 0};
    event* keep = event_new(g.base, -1, EV_PERSIST, keepalive_cb, nullptr);
    event_add(keep, &every);
    if (!g.config.server.empty()) {
        timeval again{g.config.refresh, 0};
        event_add(event_new(g.base, -1, EV_PERSIST, refresh_cb, nullptr), &again);
    }

    log("listening on " + g.config.address + ":" + std::to_string(port));
    event_base_dispatch(g.base);
    return g.exit_code;
}
