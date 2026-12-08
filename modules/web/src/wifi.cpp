#include "wifi.h"

#include <algorithm>
#include <cctype>

namespace web {
namespace {

constexpr std::size_t kMaxFound = 100;

bool hex_name(const std::string& s) {  // 1 to 32 bytes as hex
    return s.size() >= 2 && s.size() <= 64 && s.size() % 2 == 0 &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string from_hex(const std::string& h) {
    std::string out;
    auto v = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (std::size_t i = 0; i + 1 < h.size(); i += 2) out += static_cast<char>(v(h[i]) * 16 + v(h[i + 1]));
    return out;
}

// A name from the air may hold any bytes: control bytes become a dot.
std::string printable(const std::string& s) {
    std::string out;
    for (unsigned char c : s) out += (c < 0x20 || c == 0x7f) ? std::string("\xC2\xB7") : std::string(1, static_cast<char>(c));
    return out;
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 0x20) { out += ' '; }
        else out += static_cast<char>(c);
    }
    return out + "\"";
}

const char* kind_name(WifiView::Kind k) {
    switch (k) {
    case WifiView::Kind::Auto: return "auto";
    case WifiView::Kind::Waiting: return "waiting";
    case WifiView::Kind::List: return "list";
    case WifiView::Kind::Password: return "password";
    case WifiView::Kind::Done: return "done";
    }
    return "done";
}

}  // namespace

std::string to_json(const WifiView& v) {
    std::string out = std::string("{\"kind\":\"") + kind_name(v.kind) + "\",\"title\":" + quote(v.title) +
                      ",\"seconds\":" + std::to_string(v.seconds) + ",\"items\":[";
    for (std::size_t i = 0; i < v.items.size(); ++i) {
        if (i) out += ",";
        out += "{\"key\":" + quote(v.items[i].key) + ",\"label\":" + quote(v.items[i].label) + "}";
    }
    return out + "]}";
}

WifiFlow WifiFlow::saved_first() {
    WifiFlow f;
    f.unasked_ = true;
    f.kind_ = WifiView::Kind::Auto;
    f.title_ = "Connecting to Wi-Fi";
    return f;
}

void WifiFlow::interrupt() {
    if (kind_ == WifiView::Kind::Auto) {
        wanted_ = true;
        waiting("Opening the Wi-Fi list");
    }
}

WifiView WifiFlow::view() const {
    WifiView v;
    v.kind = kind_;
    v.title = title_;
    if (kind_ == WifiView::Kind::List) {
        if (saved_) v.items.push_back({"keep", "Saved network"});
        for (const Found& f : found_) v.items.push_back({f.ssid, f.open ? f.name + " (open)" : f.name});
        v.items.push_back({"scan", "Scan again"});
        v.items.push_back({"skip", "Skip Wi-Fi"});
        v.seconds = saved_ ? kWifiWaitSeconds : 0;
    }
    return v;
}

std::optional<std::string> WifiFlow::choose(const std::string& key) {
    if (kind_ != WifiView::Kind::List) return std::nullopt;
    if (key == "keep") return connecting("USE_SAVED", "the saved network");
    if (key == "scan") {
        found_.clear();
        waiting("Looking for Wi-Fi networks");
        return std::string("SCAN");
    }
    if (key == "skip") {
        done();
        return std::nullopt;
    }
    for (const Found& f : found_) {
        if (f.ssid != key) continue;
        chosen_ = f;
        if (f.open) return connecting("CONNECT " + f.ssid, f.name);
        kind_ = WifiView::Kind::Password;
        title_ = "Password for " + f.name;
    }
    return std::nullopt;
}

std::optional<std::string> WifiFlow::password(const std::optional<std::string>& entered) {
    if (kind_ != WifiView::Kind::Password) return std::nullopt;
    if (!entered) {
        list("Choose a Wi-Fi network");
        return std::nullopt;
    }
    const std::string& p = *entered;
    const bool control = std::any_of(p.begin(), p.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
    const bool key64 = p.size() == 64 && std::all_of(p.begin(), p.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    // what WPA accepts: 8 to 63 characters, or a 64-digit key
    if (p.size() < 8 || p.size() > 64 || (p.size() == 64 && !key64) || control) {
        title_ = "8 to 63 characters. Password for " + chosen_.name;
        return std::nullopt;
    }
    return connecting("CONNECT " + chosen_.ssid + " " + p, chosen_.name);
}

// NETWORK <hex> <signal> <open|secured>
std::optional<std::string> WifiFlow::event(const std::string& line) {
    if (kind_ == WifiView::Kind::Done) return std::nullopt;
    if (line.compare(0, 8, "NETWORK ") == 0) {
        const std::size_t a = line.find(' ', 8);
        const std::size_t b = a == std::string::npos ? a : line.find(' ', a + 1);
        if (b == std::string::npos) return std::nullopt;
        const std::string hex = line.substr(8, a - 8), sig = line.substr(a + 1, b - a - 1), kind = line.substr(b + 1);
        const bool digits = !sig.empty() && std::all_of(sig.begin() + (sig[0] == '-' ? 1 : 0), sig.end(),
                                                         [](unsigned char c) { return std::isdigit(c) != 0; }) &&
                            sig != "-";
        if (hex_name(hex) && digits && (kind == "open" || kind == "secured") && found_.size() < kMaxFound)
            found_.push_back({hex, printable(from_hex(hex)), kind == "open"});
    } else if (line == "NEED_NETWORK") {
        saved_ = false;
        if (unasked_) return scan_instead("Choose a Wi-Fi network");
    } else if (line == "SCAN_END") {
        list(list_title_);
        list_title_ = "Choose a Wi-Fi network";
    } else if (line == "CONNECTED") {
        if (wanted_) return scan_instead("Choose a Wi-Fi network");
        done();
    } else if (line.compare(0, 7, "FAILED ") == 0) {
        if (unasked_) return scan_instead("Could not connect: " + line.substr(7));
        list("Could not connect: " + line.substr(7));
    } else if (line == "ERROR no wifi service") {
        done();
    }
    return std::nullopt;
}

std::optional<std::string> WifiFlow::scan_instead(const std::string& then) {
    unasked_ = false;
    wanted_ = false;
    list_title_ = then;
    found_.clear();
    waiting("Looking for Wi-Fi networks");
    return std::string("SCAN");
}

std::optional<std::string> WifiFlow::connecting(const std::string& command, const std::string& name) {
    waiting("Connecting to " + name);
    return command;
}

void WifiFlow::waiting(const std::string& text) {
    kind_ = WifiView::Kind::Waiting;
    title_ = text;
}

void WifiFlow::list(const std::string& text) {
    kind_ = WifiView::Kind::List;
    title_ = text;
}

void WifiFlow::done() {
    kind_ = WifiView::Kind::Done;
    title_.clear();
}

}  // namespace web
