#include "view.h"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "font.h"

namespace oled {
namespace {

std::string word_of(std::string_view line) { return std::string(line.substr(0, line.find(' '))); }
std::string rest_of(std::string_view line) {
    const auto sp = line.find(' ');
    return sp == std::string_view::npos ? "" : std::string(line.substr(sp + 1));
}

// The "kind" of the page's Wi-Fi view: {"kind":"list",...}. Empty if there is none.
std::string kind_of(std::string_view json) {
    const std::string_view key = "\"kind\":\"";
    const auto at = json.find(key);
    if (at == std::string_view::npos) return "";
    const auto from = at + key.size();
    const auto to = json.find('"', from);
    return to == std::string_view::npos ? "" : std::string(json.substr(from, to - from));
}

}  // namespace

std::string clean(std::string_view text, std::size_t max) {
    std::string out;
    for (unsigned char c : text) {
        if (out.size() >= max) break;
        out += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
    }
    return out;
}

bool Model::in_call() const {
    return screen_ == Screen::Calling || screen_ == Screen::Ringing || screen_ == Screen::Incoming ||
           screen_ == Screen::Connected;
}

void Model::connected(bool up) {
    stream_ = up;
    if (!up) {
        registered_ = false;
        if (in_call()) note_.clear();  // the call state is unknown now: the bridge tells it again
    }
    settle();
}

// When no call is going, the screen follows what the page would show.
void Model::settle() {
    if (in_call() && stream_) return;
    if (!stream_) screen_ = Screen::Offline;
    else if (wifi_up_ || !setup_.empty() || !registered_) screen_ = Screen::Setup;
    else screen_ = Screen::Ready;
}

void Model::event(std::string_view line, Clock::time_point now) {
    const std::string word = word_of(line);
    const std::string rest = rest_of(line);
    stream_ = true;
    if (word == "WIFI") {
        wifi_kind_ = kind_of(rest);
        wifi_up_ = wifi_kind_ != "done";
        settle();
    } else if (word == "REGISTERED") {
        registered_ = true;
        setup_.clear();
        note_.clear();
        settle();
    } else if (word == "REGISTER_FAILED") {
        registered_ = false;
        setup_ = "Cannot register (" + clean(rest, 8) + ")";
        settle();
    } else if (word == "NEED_ACCOUNT") {
        registered_ = false;
        setup_ = "Login needed";
        settle();
    } else if (word == "NEED_CODE") {
        registered_ = false;
        setup_ = "Activation needed";
        settle();
    } else if (word == "ENROLLING") {
        if (!registered_) {
            setup_ = "Activating...";
            settle();
        }
    } else if (word == "RINGING") {
        screen_ = Screen::Ringing;
    } else if (word == "INCOMING") {
        // "<sip-uri> [name]": the name if there is one, else the address without "sip:".
        const auto sp = rest.find(' ');
        const std::string uri = sp == std::string::npos ? rest : rest.substr(0, sp);
        const std::string name = sp == std::string::npos ? "" : rest.substr(sp + 1);
        who_ = clean(name.empty() ? (uri.rfind("sip:", 0) == 0 ? uri.substr(4) : uri) : name, 40);
        screen_ = Screen::Incoming;
        last_press_ = now;
        note_.clear();
    } else if (word == "CONNECTED") {
        screen_ = Screen::Connected;
    } else if (word == "ENDED") {
        note_ = "Ended: " + clean(rest, 30);
        screen_ = Screen::Ready;  // leaves the call; settle() picks the right idle screen
        settle();
    } else if (word == "ERROR") {
        note_ = "Error: " + clean(rest, 30);
    }
}

void Model::set_peers(std::string_view body) {
    std::vector<Peer> peers;
    std::size_t pos = 0;
    while (pos <= body.size()) {
        std::size_t end = body.find('\n', pos);
        if (end == std::string_view::npos) end = body.size();
        std::string_view line = body.substr(pos, end - pos);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (line.rfind("sip:", 0) == 0) {
            const auto sp = line.find(' ');
            Peer p;
            p.uri = std::string(line.substr(0, sp));
            p.name = clean(sp == std::string_view::npos ? line.substr(4) : line.substr(sp + 1), 40);
            // The command line takes no control byte: such an address is not listed.
            const bool plain = std::none_of(p.uri.begin(), p.uri.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; });
            if (plain) peers.push_back(std::move(p));
        }
        pos = end + 1;
    }
    peers_ = std::move(peers);
    selected_ = peers_.empty() ? 0 : std::min(selected_, peers_.size() - 1);
}

bool Model::guarded(Clock::time_point now) const {
    return last_press_ != Clock::time_point{} && now - last_press_ < kGuard;
}

std::vector<std::string> Model::press(Button button, Clock::time_point now) {
    std::vector<std::string> commands;
    if (screen_ == Screen::Ready) {
        if (button == Button::Up) {
            if (selected_ > 0) --selected_;
        } else if (button == Button::Down) {
            if (selected_ + 1 < peers_.size()) ++selected_;
        } else if (!peers_.empty() && !guarded(now)) {
            who_ = peers_[selected_].name;
            screen_ = Screen::Calling;
            note_.clear();
            commands.push_back("CALL " + peers_[selected_].uri);
            last_press_ = now;
        }
    } else if (screen_ == Screen::Setup) {
        // The Wi-Fi list is waiting for an answer: A skips Wi-Fi (the network is already up another way).
        if (wifi_up_ && wifi_kind_ == "list" && button == Button::A && !guarded(now)) {
            commands.push_back("WIFI choose skip");
            last_press_ = now;
        }
    } else if (screen_ == Screen::Calling || screen_ == Screen::Ringing || screen_ == Screen::Connected) {
        if ((button == Button::B || button == Button::Select) && !guarded(now)) {
            commands.push_back("HANGUP");
            last_press_ = now;
        }
    } else if (screen_ == Screen::Incoming) {
        if ((button == Button::A || button == Button::Select) && !guarded(now)) {
            commands.push_back("ANSWER");
            last_press_ = now;
        } else if (button == Button::B && !guarded(now)) {
            commands.push_back("DECLINE");
            last_press_ = now;
        }
    }
    return commands;
}

std::vector<std::string> Model::lines() const {
    std::vector<std::string> out;
    switch (screen_) {
        case Screen::Offline:
            out = {"Softphone", "Connecting..."};
            break;
        case Screen::Setup:
            if (wifi_up_ && (wifi_kind_ == "auto" || wifi_kind_ == "waiting")) {
                out = {"Set up", "Connecting Wi-Fi...", "Please wait"};
            } else if (wifi_up_ && wifi_kind_ == "list") {
                out = {"Set up", "Wi-Fi not chosen", "A: skip Wi-Fi", "Or open the page on", "the device to choose"};
            } else if (wifi_up_ && wifi_kind_ == "password") {
                out = {"Set up", "Wi-Fi password", "Open the page on", "the device to type it"};
            } else if (wifi_up_) {
                out = {"Set up", "Wi-Fi setup", "Open the page on", "the device to go on"};
            } else {
                out = {"Set up", setup_.empty() ? "Starting..." : setup_, "Open the page on", "the device to go on"};
            }
            break;
        case Screen::Ready: {
            out.push_back("Ready");
            if (peers_.empty()) {
                out.push_back("No phones listed");
            } else {
                // Five rows, the chosen one in the middle when the list is long.
                const std::size_t rows = 5;
                std::size_t first = selected_ > 2 ? selected_ - 2 : 0;
                if (first + rows > peers_.size()) first = peers_.size() > rows ? peers_.size() - rows : 0;
                for (std::size_t i = first; i < peers_.size() && i < first + rows; ++i)
                    out.push_back((i == selected_ ? ">" : " ") + clean(peers_[i].name, 20));
            }
            if (!note_.empty()) out.push_back(clean(note_, 21));
            break;
        }
        case Screen::Calling:
            out = {"Calling...", who_, "B: cancel"};
            break;
        case Screen::Ringing:
            out = {"Ringing...", who_, "B: cancel"};
            break;
        case Screen::Incoming:
            out = {"Incoming call", who_, "A: accept  B: decline"};
            break;
        case Screen::Connected:
            out = {"In a call", who_, "B: hang up"};
            break;
    }
    return out;
}

Frame Model::render() const {
    Frame frame;
    const auto text = lines();
    // The title: dark letters on a lit bar, the width of the screen.
    if (!text.empty()) {
        frame.fill(0, 0, kWidth, kCellHeight, true);
        frame.text(1, 0, clean(text[0], 21), 1, true);
    }
    const bool big = screen_ == Screen::Calling || screen_ == Screen::Ringing || screen_ == Screen::Incoming ||
                     screen_ == Screen::Connected;
    if (big && text.size() >= 3) {
        // The name in double size over two rows of ten characters; the hint at the bottom.
        const std::string name = text[1];
        frame.text(0, 14, name.substr(0, 10), 2);
        if (name.size() > 10) frame.text(0, 32, name.substr(10, 10), 2);
        frame.text(0, 56, clean(text[2], 21), 1);
    } else {
        int row = 1;
        for (std::size_t i = 1; i < text.size() && row < 8; ++i, ++row) {
            const bool chosen = !text[i].empty() && text[i][0] == '>' && screen_ == Screen::Ready;
            if (chosen) frame.fill(0, row * 8, kWidth, 8, true);
            frame.text(1, row * 8, clean(text[i], 21), 1, chosen);
        }
        // What the buttons do, on the last row (the list and a note stop before it).
        if (screen_ == Screen::Ready && !peers_.empty()) frame.text(1, 56, "Up/Down  A: call", 1);
    }
    return frame;
}

}  // namespace oled
