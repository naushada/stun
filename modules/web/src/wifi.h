// The Wi-Fi screen's steps for the web bridge (softphone/SPEC.md section 7c): fed
// with wifi-helper's lines, it answers with the helper's commands. No I/O. It
// follows softphone/ui/src/softphone/WifiFlow.java.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace web {

struct WifiItem {
    std::string key;     // what choose() takes back
    std::string label;
};

struct WifiView {
    // Auto: connecting to the saved network unasked; a press may interrupt.
    enum class Kind { Auto, Waiting, List, Password, Done };
    Kind kind = Kind::Waiting;
    std::string title;
    std::vector<WifiItem> items;   // List only
    int seconds = 0;               // List only: before the saved network is used; 0 = no countdown
};

constexpr int kWifiWaitSeconds = 15;

// {"kind":"list","title":"...","seconds":15,"items":[{"key":"..","label":".."}]}
std::string to_json(const WifiView& v);

class WifiFlow {
public:
    // Starts with a scan and the list: send start() ("SCAN").
    WifiFlow() = default;
    // Connects to the saved network without asking ("USE_SAVED"). The list appears
    // only if there is none, it fails, or interrupt() is called.
    static WifiFlow saved_first();

    std::string start() const { return unasked_ ? "USE_SAVED" : "SCAN"; }
    void interrupt();
    WifiView view() const;

    // An item of the list was pressed; may answer with a command for the helper.
    std::optional<std::string> choose(const std::string& key);
    // The password screen's answer: nothing goes back to the list.
    std::optional<std::string> password(const std::optional<std::string>& entered);
    // The list's countdown ran out.
    std::optional<std::string> expired() { return choose("keep"); }
    // A line from the helper; may answer with a command for it.
    std::optional<std::string> event(const std::string& line);
    // The helper has gone: carry on without it.
    void closed() { done(); }

private:
    struct Found {
        std::string ssid;   // hex, as the helper says it
        std::string name;
        bool open;
    };

    std::optional<std::string> scan_instead(const std::string& then);
    std::optional<std::string> connecting(const std::string& command, const std::string& name);
    void waiting(const std::string& text);
    void list(const std::string& text);
    void done();

    std::vector<Found> found_;
    WifiView::Kind kind_ = WifiView::Kind::Waiting;
    std::string title_ = "Looking for Wi-Fi networks";
    bool saved_ = true;            // until the helper says otherwise
    Found chosen_{"", "", false};
    bool unasked_ = false;         // trying the saved network by itself
    bool wanted_ = false;          // a press asked for the list meanwhile
    std::string list_title_ = "Choose a Wi-Fi network";  // after the next scan
};

}  // namespace web
