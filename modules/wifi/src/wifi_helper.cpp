#include "wifi_helper.h"

#include "control_protocol.h"  // LineSplitter
#include "lua_config.h"
#include "unix_dgram.h"

#include <openssl/evp.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <deque>
#include <map>
#include <optional>
#include <vector>

namespace wifi {

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr milliseconds kReplyTimeout{5000};
constexpr milliseconds kStep{50};
constexpr std::size_t kMaxNetworks = 50;

struct Network {
    std::string ssid;      // hex
    std::string password;  // never log it
    std::string security;  // wpa_supplicant key_mgmt: NONE, WPA-PSK or SAE
};

bool printable(const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= ' ' && c <= '~'; });
}

bool is_hex(const std::string& s) {
    return !s.empty() && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool valid_ssid(const std::string& hex) {
    return is_hex(hex) && hex.size() % 2 == 0 && hex.size() <= 64;
}

// 8 to 63 characters, or a 64-digit key.
bool valid_password(const std::string& p) {
    if (p.size() == 64) return p.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
    return p.size() >= 8 && p.size() <= 63 && printable(p);
}

int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The key that wpa_supplicant derives from a WPA2 passphrase: PBKDF2 with
// HMAC-SHA1, the network name as salt, 4096 rounds, 256 bits, as 64 hex digits.
// Saved in place of the passphrase, so the passphrase itself is not kept.
// Empty on failure. (WPA3 needs the passphrase itself; it cannot be derived.)
std::string derive_key(const std::string& passphrase, const std::string& ssid_hex) {
    std::string ssid;
    for (std::size_t i = 0; i + 1 < ssid_hex.size(); i += 2)
        ssid.push_back(static_cast<char>(digit(ssid_hex[i]) * 16 + digit(ssid_hex[i + 1])));
    unsigned char key[32];
    if (PKCS5_PBKDF2_HMAC_SHA1(passphrase.data(), static_cast<int>(passphrase.size()),
                               reinterpret_cast<const unsigned char*>(ssid.data()),
                               static_cast<int>(ssid.size()), 4096, sizeof key, key) != 1)
        return "";
    static const char digits[] = "0123456789abcdef";
    std::string hex;
    for (unsigned char b : key) {
        hex.push_back(digits[b >> 4]);
        hex.push_back(digits[b & 15]);
    }
    return hex;
}

// Undo wpa_supplicant's escaping of a network name.
std::string unescape(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out += s[i];
            continue;
        }
        const char c = s[++i];
        if (c == 'n') out += '\n';
        else if (c == 'r') out += '\r';
        else if (c == 't') out += '\t';
        else if (c == 'e') out += '\x1b';
        else if (c == 'x' && i + 2 < s.size() && digit(s[i + 1]) >= 0 && digit(s[i + 2]) >= 0) {
            out += static_cast<char>(digit(s[i + 1]) * 16 + digit(s[i + 2]));
            i += 2;
        } else {
            out += c;
        }
    }
    return out;
}

std::string to_hex(const std::string& s) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (const char c : s) {
        const auto b = static_cast<unsigned char>(c);
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

// The key_mgmt to use for a scan result's flags; empty if not supported.
std::string security_of(const std::string& flags) {
    if (flags.find("PSK") != std::string::npos) return "WPA-PSK";
    if (flags.find("SAE") != std::string::npos) return "SAE";
    if (flags.find("EAP") != std::string::npos || flags.find("WEP") != std::string::npos ||
        flags.find("WPA") != std::string::npos || flags.find("RSN") != std::string::npos)
        return "";
    return "NONE";
}

class Session {
public:
    Session(const Options& options, int out_fd) : options_(options), out_(out_fd) {}

    bool start() {
        if (!wpa_.open(options_.local, options_.control) || !ok("ATTACH")) {
            emit("ERROR no wifi service");
            return false;
        }
        if (!saved()) emit("NEED_NETWORK");
        return true;
    }

    int wpa_fd() const { return wpa_.fd(); }
    bool quitting() const { return quit_; }

    void command(const std::string& line, bool too_long) {
        const bool connect = !too_long && line.rfind("CONNECT ", 0) == 0;
        std::optional<Network> wanted;
        if (connect) wanted = parse_connect(line.substr(8));
        if (!too_long && line == "QUIT") {
            quit_ = true;
        } else if (too_long || (line != "SCAN" && line != "USE_SAVED" && !wanted)) {
            emit("ERROR unknown command");
        } else if (state_ != State::Idle) {
            emit("ERROR busy");
        } else if (line == "SCAN") {
            scan();
        } else if (wanted) {
            join(*wanted);
        } else if (auto network = saved()) {
            join(*network);
        } else {
            emit("NEED_NETWORK");
        }
    }

    // Handle what wpa_supplicant has said and any deadline that has passed.
    void tick() {
        while (auto message = wpa_.receive(milliseconds(0))) {
            if (!message->empty() && message->front() == '<') events_.push_back(*message);
        }
        while (!events_.empty()) {
            const std::string event = events_.front();
            events_.pop_front();
            handle(event);
        }
        if (state_ != State::Idle && Clock::now() >= deadline_) {
            if (state_ == State::Scanning)
                report_scan();
            else
                fail("timeout");
        }
    }

private:
    enum class State { Idle, Scanning, Connecting };

    void emit(const std::string& line) {
        const std::string data = line + "\n";
        std::size_t done = 0;
        while (done < data.size()) {
            const ssize_t n = ::write(out_, data.data() + done, data.size() - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                quit_ = true;
                return;
            }
            done += static_cast<std::size_t>(n);
        }
    }

    // Send a command and return its reply, keeping events that arrive first.
    std::string request(const std::string& command) {
        if (!wpa_.send(command)) return "";
        const auto deadline = Clock::now() + kReplyTimeout;
        while (Clock::now() < deadline) {
            auto message = wpa_.receive(kStep);
            if (!message) continue;
            if (!message->empty() && message->front() == '<')
                events_.push_back(*message);
            else
                return *message;
        }
        return "";
    }

    bool ok(const std::string& command) { return request(command) == "OK\n"; }

    std::optional<Network> parse_connect(const std::string& rest) const {
        const auto space = rest.find(' ');
        Network network;
        network.ssid = rest.substr(0, space);
        if (!valid_ssid(network.ssid)) return std::nullopt;
        if (space == std::string::npos) {
            network.security = "NONE";
            return network;
        }
        network.password = rest.substr(space + 1);
        if (!valid_password(network.password)) return std::nullopt;
        const auto seen = scanned_.find(network.ssid);
        network.security =
            seen != scanned_.end() && seen->second == "SAE" ? "SAE" : "WPA-PSK";
        return network;
    }

    std::optional<Network> saved() const {
        framework::LuaConfig file;
        file.load_file(options_.saved);
        auto table = file.string_table("wifi");
        Network network{table["ssid"], table["password"], table["security"]};
        const bool open = network.security == "NONE";
        if (!valid_ssid(network.ssid) ||
            (!open && network.security != "WPA-PSK" && network.security != "SAE") ||
            (!open && !valid_password(network.password)))
            return std::nullopt;
        return network;
    }

    // Make this the only network and select it.
    bool select(const Network& network) {
        ok("REMOVE_NETWORK all");
        std::string id = request("ADD_NETWORK");
        if (!id.empty() && id.back() == '\n') id.pop_back();
        if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) return false;
        const std::string set = "SET_NETWORK " + id + " ";
        if (!ok(set + "ssid " + network.ssid) || !ok(set + "key_mgmt " + network.security))
            return false;
        if (network.security == "SAE") {
            if (!ok(set + "ieee80211w 2") ||
                !ok(set + "sae_password \"" + network.password + "\""))
                return false;
        } else if (network.security == "WPA-PSK") {
            // a 64-digit key goes unquoted
            const std::string& p = network.password;
            if (!ok(set + "psk " + (p.size() == 64 ? p : "\"" + p + "\""))) return false;
        }
        return ok("SELECT_NETWORK " + id);
    }

    void join(const Network& network) {
        events_.clear();  // about an earlier network
        while (wpa_.receive(milliseconds(0))) {}
        if (!select(network)) {
            emit("FAILED cannot configure");
            return;
        }
        joining_ = network;
        state_ = State::Connecting;
        deadline_ = Clock::now() + options_.connect_timeout;
    }

    void fail(const std::string& why) {
        state_ = State::Idle;
        emit("FAILED " + why);
        if (auto network = saved()) select(*network);  // go back, quietly
        events_.clear();
    }

    void scan() {
        const std::string reply = request("SCAN");
        if (reply != "OK\n" && reply != "FAIL-BUSY\n") {
            emit("FAILED cannot scan");
            return;
        }
        state_ = State::Scanning;
        deadline_ = Clock::now() + options_.scan_timeout;
    }

    void report_scan() {
        state_ = State::Idle;
        const std::string results = request("SCAN_RESULTS");
        std::map<std::string, std::pair<int, std::string>> best;  // ssid: signal, security
        std::size_t start = results.find('\n');                  // skip the header
        while (start != std::string::npos && ++start < results.size()) {
            const std::size_t end = results.find('\n', start);
            const std::string line = results.substr(start, end - start);
            start = end;
            // bssid, frequency, signal, flags, ssid
            std::vector<std::string> field;
            std::size_t from = 0;
            for (int i = 0; i < 4; ++i) {
                const std::size_t tab = line.find('\t', from);
                if (tab == std::string::npos) break;
                field.push_back(line.substr(from, tab - from));
                from = tab + 1;
            }
            if (field.size() != 4) continue;
            const std::string name = unescape(line.substr(from));
            const std::string security = security_of(field[3]);
            if (name.find_first_not_of('\0') == std::string::npos || name.size() > 32 ||
                security.empty())
                continue;
            const int signal = std::atoi(field[2].c_str());
            const std::string ssid = to_hex(name);
            const auto found = best.find(ssid);
            if (found == best.end() || signal > found->second.first)
                best[ssid] = {signal, security};
        }
        std::vector<std::pair<std::string, std::pair<int, std::string>>> list(best.begin(),
                                                                              best.end());
        std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
            return a.second.first > b.second.first;
        });
        if (list.size() > kMaxNetworks) list.resize(kMaxNetworks);
        scanned_.clear();
        for (const auto& [ssid, found] : list) {
            scanned_[ssid] = found.second;
            emit("NETWORK " + ssid + " " + std::to_string(found.first) +
                 (found.second == "NONE" ? " open" : " secured"));
        }
        emit("SCAN_END");
    }

    void handle(const std::string& event) {
        const auto has = [&](const char* what) { return event.find(what) != std::string::npos; };
        if (state_ == State::Scanning && has("CTRL-EVENT-SCAN-RESULTS")) {
            report_scan();
        } else if (state_ == State::Connecting && has("CTRL-EVENT-CONNECTED")) {
            state_ = State::Idle;
            std::string secret = joining_.password;
            if (joining_.security == "WPA-PSK" && secret.size() != 64) {
                const std::string key = derive_key(secret, joining_.ssid);
                if (!key.empty()) secret = key;  // else keep the passphrase: still works
            }
            if (!framework::lua_file::write_table(options_.saved, "wifi",
                                                  {{"ssid", joining_.ssid},
                                                   {"password", secret},
                                                   {"security", joining_.security}}))
                emit("ERROR cannot save the network");
            emit("CONNECTED");
        } else if (state_ == State::Connecting && has("reason=WRONG_KEY")) {
            fail("wrong password");
        }
    }

    const Options& options_;
    int out_;
    framework::UnixDgram wpa_;
    std::deque<std::string> events_;
    std::map<std::string, std::string> scanned_;  // ssid: key_mgmt
    Network joining_;
    State state_ = State::Idle;
    Clock::time_point deadline_;
    bool quit_ = false;
};

}  // namespace

bool run(const Options& options, int in_fd, int out_fd, int stop_fd) {
    Session session(options, out_fd);
    if (!session.start()) return false;
    sip::control::LineSplitter splitter;
    while (!session.quitting()) {
        pollfd fds[3] = {{in_fd, POLLIN, 0}, {session.wpa_fd(), POLLIN, 0}, {stop_fd, POLLIN, 0}};
        if (::poll(fds, 3, static_cast<int>(kStep.count())) < 0 && errno != EINTR) break;
        if (fds[2].revents) break;
        session.tick();
        if (fds[0].revents) {
            char buffer[512];
            const ssize_t n = ::read(in_fd, buffer, sizeof(buffer));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            for (const auto& line : splitter.feed({buffer, static_cast<std::size_t>(n)})) {
                if (session.quitting()) break;
                session.command(line.text, line.too_long);
            }
        }
    }
    return true;
}

}  // namespace wifi
