#include "lua_config.h"
#include "wifi_helper.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
#define CHECK_EQ(a, b) \
    do { const std::string got = (a), want = (b); if (got != want) { \
        std::printf("FAIL %s:%d: got [%s], want [%s]\n", __FILE__, __LINE__, got.c_str(), want.c_str()); \
        ++failures; } } while (0)

std::string hex(const std::string& s) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (unsigned char c : s) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

// A stand-in for wpa_supplicant: one network's password is right.
class Supplicant {
public:
    explicit Supplicant(const std::string& path) : path_(path) {
        fd_ = ::socket(AF_UNIX, SOCK_DGRAM, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::strncpy(a.sun_path, path.c_str(), sizeof(a.sun_path) - 1);
        CHECK(::bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0);
        thread_ = std::thread([this] { serve(); });
    }
    ~Supplicant() {
        stop_ = true;
        thread_.join();
        ::close(fd_);
        ::unlink(path_.c_str());
    }

    std::string results =
        "bssid / frequency / signal level / flags / ssid\n"
        "aa\t2412\t-70\t[WPA2-PSK-CCMP][ESS]\thome\n"
        "bb\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\thome\n"
        "cc\t2412\t-55\t[ESS]\tcafe \\\"free\\\"\\x21\n"
        "dd\t2412\t-30\t[WPA2-EAP-CCMP][ESS]\toffice\n"
        "ee\t2412\t-30\t[WEP][ESS]\told\n"
        "ff\t2412\t-30\t[WPA2-PSK-CCMP][ESS]\t\\x00\\x00\n"
        "gg\t2412\t-80\t[WPA2-SAE-CCMP][ESS]\tnew\n";
    std::string right_password = "right pass";
    bool silent = false;  // never answers a connection attempt

    std::vector<std::string> commands() {
        std::lock_guard<std::mutex> lock(mutex_);
        return commands_;
    }
    // Settings of the network last selected.
    std::map<std::string, std::string> selected() {
        std::lock_guard<std::mutex> lock(mutex_);
        return network_;
    }

private:
    void serve() {
        while (!stop_) {
            pollfd p{fd_, POLLIN, 0};
            if (::poll(&p, 1, 20) <= 0) continue;
            char buf[4096];
            sockaddr_un from{};
            socklen_t len = sizeof(from);
            const ssize_t n = ::recvfrom(fd_, buf, sizeof(buf), 0,
                                         reinterpret_cast<sockaddr*>(&from), &len);
            if (n <= 0) continue;
            const std::string cmd(buf, static_cast<std::size_t>(n));
            auto send = [&](const std::string& m) {
                ::sendto(fd_, m.data(), m.size(), 0, reinterpret_cast<sockaddr*>(&from), len);
            };
            std::lock_guard<std::mutex> lock(mutex_);
            commands_.push_back(cmd);
            if (cmd == "SCAN") {
                send("OK\n");
                send("<3>CTRL-EVENT-SCAN-STARTED ");
                send("<3>CTRL-EVENT-SCAN-RESULTS ");
            } else if (cmd == "SCAN_RESULTS") {
                send(results);
            } else if (cmd == "ADD_NETWORK") {
                network_.clear();
                send("0\n");
            } else if (cmd.rfind("SET_NETWORK 0 ", 0) == 0) {
                const std::string rest = cmd.substr(14);
                const auto space = rest.find(' ');
                network_[rest.substr(0, space)] = rest.substr(space + 1);
                send("OK\n");
            } else if (cmd == "SELECT_NETWORK 0") {
                send("OK\n");
                if (silent) continue;
                const bool open = network_["key_mgmt"] == "NONE";
                const std::string quoted = "\"" + right_password + "\"";
                // the key derived from "right pass" for the network "home"
                const std::string derived_home =
                    "3d5e6c07041f31b9eee8a5a88a3c063df5116260a361429bec72b56dafe14d6e";
                if (open || network_["psk"] == quoted || network_["psk"] == derived_home ||
                    network_["sae_password"] == quoted)
                    send("<3>CTRL-EVENT-CONNECTED - Connection to aa completed");
                else
                    send("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 reason=WRONG_KEY");
            } else {
                send("OK\n");
            }
        }
    }

    std::string path_;
    int fd_ = -1;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::vector<std::string> commands_;
    std::map<std::string, std::string> network_;
};

struct Dir {
    Dir() {
        char name[] = "/tmp/wifi_XXXXXX";
        CHECK(::mkdtemp(name) != nullptr);
        path = name;
    }
    ~Dir() {
        ::unlink(saved().c_str());
        ::rmdir(path.c_str());
    }
    std::string control() const { return path + "/wlan0"; }
    std::string saved() const { return path + "/wifi.lua"; }
    std::map<std::string, std::string> network() const {
        framework::LuaConfig lua;
        lua.load_file(saved());
        return lua.string_table("wifi");
    }
    std::string path;
};

// The helper on a thread, spoken to through pipes.
class Helper {
public:
    explicit Helper(const Dir& dir, std::chrono::milliseconds timeout = 2000ms) {
        CHECK(::pipe(in_) == 0 && ::pipe(out_) == 0);
        wifi::Options options;
        options.control = dir.control();
        options.local = dir.path + "/helper";
        options.saved = dir.saved();
        options.connect_timeout = timeout;
        options.scan_timeout = 1000ms;
        thread_ = std::thread([this, options] {
            ok_ = wifi::run(options, in_[0], out_[1]);
            ::close(out_[1]);
        });
    }
    ~Helper() {
        if (in_[1] >= 0) ::close(in_[1]);
        thread_.join();
        ::close(in_[0]);
        ::close(out_[0]);
    }
    void send(const std::string& line) {
        const std::string data = line + "\n";
        CHECK(::write(in_[1], data.data(), data.size()) == static_cast<ssize_t>(data.size()));
    }
    std::string event(std::chrono::milliseconds wait = 3000ms) {
        const auto deadline = std::chrono::steady_clock::now() + wait;
        for (;;) {
            const auto end = pending_.find('\n');
            if (end != std::string::npos) {
                const std::string line = pending_.substr(0, end);
                pending_.erase(0, end + 1);
                return line;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            pollfd p{out_[0], POLLIN, 0};
            if (left <= 0ms || ::poll(&p, 1, static_cast<int>(left.count())) <= 0) return "(none)";
            char buf[512];
            const ssize_t n = ::read(out_[0], buf, sizeof(buf));
            if (n <= 0) return "(closed)";
            pending_.append(buf, static_cast<std::size_t>(n));
        }
    }
    bool ok() const { return ok_; }

private:
    int in_[2]{-1, -1};
    int out_[2]{-1, -1};
    std::thread thread_;
    std::atomic<bool> ok_{false};
    std::string pending_;
};

void test_scan() {
    Dir dir;
    Supplicant wpa(dir.control());
    Helper helper(dir);
    CHECK_EQ(helper.event(), "NEED_NETWORK");
    helper.send("SCAN");
    // strongest first, one per name; enterprise, WEP and hidden are left out
    CHECK_EQ(helper.event(), "NETWORK " + hex("home") + " -40 secured");
    CHECK_EQ(helper.event(), "NETWORK " + hex("cafe \"free\"!") + " -55 open");
    CHECK_EQ(helper.event(), "NETWORK " + hex("new") + " -80 secured");
    CHECK_EQ(helper.event(), "SCAN_END");
}

void test_connect_and_save() {
    Dir dir;
    Supplicant wpa(dir.control());
    {
        Helper helper(dir);
        CHECK_EQ(helper.event(), "NEED_NETWORK");
        helper.send("SCAN");
        while (helper.event() != "SCAN_END" && failures == 0) {}
        helper.send("CONNECT " + hex("home") + " wrong pass");
        CHECK_EQ(helper.event(), "FAILED wrong password");
        CHECK(::access(dir.saved().c_str(), F_OK) != 0);

        helper.send("CONNECT " + hex("home") + " right pass");
        CHECK_EQ(helper.event(), "CONNECTED");
        CHECK(wpa.selected().at("ssid") == hex("home"));
        CHECK(wpa.selected().at("key_mgmt") == "WPA-PSK");
        CHECK(dir.network().at("ssid") == hex("home"));
        // the passphrase is not kept: the derived key is (PBKDF2, "home", "right pass")
        CHECK(dir.network().at("password") ==
              "3d5e6c07041f31b9eee8a5a88a3c063df5116260a361429bec72b56dafe14d6e");
        struct stat info {};
        CHECK(::stat(dir.saved().c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);

        // a mistake keeps the saved network and goes back to it
        helper.send("CONNECT " + hex("new") + " mistaken!");
        CHECK_EQ(helper.event(), "FAILED wrong password");
        CHECK(dir.network().at("ssid") == hex("home"));
        CHECK_EQ(helper.event(300ms), "(none)");
        CHECK(wpa.selected().at("ssid") == hex("home"));

        // WPA3 only
        helper.send("CONNECT " + hex("new") + " right pass");
        CHECK_EQ(helper.event(), "CONNECTED");
        CHECK(wpa.selected().at("key_mgmt") == "SAE");
        CHECK(wpa.selected().at("ieee80211w") == "2");
    }
    // the next start uses the saved one, without a scan
    Helper helper(dir);
    helper.send("USE_SAVED");
    CHECK_EQ(helper.event(), "CONNECTED");
    CHECK(wpa.selected().at("ssid") == hex("new"));
    CHECK(wpa.selected().at("key_mgmt") == "SAE");
}

void test_open_network_and_nothing_saved() {
    Dir dir;
    Supplicant wpa(dir.control());
    Helper helper(dir);
    CHECK_EQ(helper.event(), "NEED_NETWORK");
    helper.send("USE_SAVED");
    CHECK_EQ(helper.event(), "NEED_NETWORK");
    helper.send("CONNECT " + hex("cafe"));  // not scanned: open as no password
    CHECK_EQ(helper.event(), "CONNECTED");
    CHECK(wpa.selected().at("key_mgmt") == "NONE");
    CHECK(wpa.selected().count("psk") == 0);
}

void test_timeout() {
    Dir dir;
    Supplicant wpa(dir.control());
    wpa.silent = true;
    Helper helper(dir, 600ms);
    CHECK_EQ(helper.event(), "NEED_NETWORK");
    helper.send("CONNECT " + hex("home") + " right pass");
    helper.send("SCAN");
    CHECK_EQ(helper.event(), "ERROR busy");
    CHECK_EQ(helper.event(), "FAILED timeout");
    CHECK(::access(dir.saved().c_str(), F_OK) != 0);
}

void test_bad_commands() {
    Dir dir;
    Supplicant wpa(dir.control());
    Helper helper(dir);
    CHECK_EQ(helper.event(), "NEED_NETWORK");
    const std::string long_name(66, 'a');
    const std::string bad[] = {
        "", "scan", "CONNECT", "CONNECT ", "CONNECT zz password1", "CONNECT abc password1",
        "CONNECT " + long_name + " password1", "CONNECT 6869 short", "CONNECT 6869 ",
        "CONNECT 6869 " + std::string(65, 'p'), "CONNECT 6869 pass\tword",
        std::string(600, 'x')};
    for (const auto& line : bad) {
        helper.send(line);
        CHECK_EQ(helper.event(), "ERROR unknown command");
    }
    for (const auto& command : wpa.commands()) CHECK(command == "ATTACH");
    helper.send("QUIT");
    CHECK_EQ(helper.event(), "(closed)");
    CHECK(helper.ok());
}

void test_no_supplicant() {
    Dir dir;
    Helper helper(dir);
    CHECK_EQ(helper.event(), "ERROR no wifi service");
    CHECK_EQ(helper.event(), "(closed)");
    CHECK(!helper.ok());
}

}  // namespace

int main() {
    test_scan();
    test_connect_and_save();
    test_open_network_and_nothing_saved();
    test_timeout();
    test_bad_commands();
    test_no_supplicant();
    if (failures) return 1;
    std::puts("wifi helper: all tests passed");
    return 0;
}
