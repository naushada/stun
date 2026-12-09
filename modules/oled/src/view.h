// view.h — what the OLED shows and what its buttons do. Pure logic: events from the
// web bridge and button presses go in; lines to draw and commands to send come out.
// No clock of its own: the caller passes the time (std::chrono), so tests control it.
#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "frame.h"

namespace oled {

using Clock = std::chrono::steady_clock;

enum class Button { Up, Down, Select, A, B };

struct Peer {
    std::string uri;
    std::string name;
};

enum class Screen { Offline, Setup, Ready, Calling, Ringing, Incoming, Connected };

// A press of Select, A or B within this long of the last one, or of an incoming call,
// is ignored for the buttons that call, answer or hang up (a key already on its way
// must not take a call). Moving in the list is never held back.
constexpr std::chrono::milliseconds kGuard{1000};

class Model {
public:
    // The bridge's event stream is up or lost.
    void connected(bool up);
    // One line of the event stream, without "data: " (same lines the web page gets).
    void event(std::string_view line, Clock::time_point now);
    // The body of GET /peers: lines "sip:uri name"; other lines are ignored.
    void set_peers(std::string_view body);
    // A button press. Returns the commands to POST to /command, in order. A command that
    // starts with "WIFI " is an answer of the Wi-Fi screen: the rest is POSTed to /wifi.
    std::vector<std::string> press(Button button, Clock::time_point now);

    Screen screen() const { return screen_; }
    // The lines drawn, top to bottom: a title, then the body. A line starting with '>' is the
    // chosen one in a list. Text only, printable ASCII, already cut to the screen.
    std::vector<std::string> lines() const;
    Frame render() const;

    // The selected peer's index, and the last note (a call that ended, an error).
    std::size_t selected() const { return selected_; }
    const std::string& note() const { return note_; }

private:
    Screen screen_ = Screen::Offline;
    std::vector<Peer> peers_;
    std::size_t selected_ = 0;
    std::string who_;         // the caller, or the peer being called
    std::string note_;        // "Call ended: ...", "Error: ..."
    std::string setup_;       // why the page is needed
    bool wifi_up_ = false;    // the Wi-Fi screen of the page is up (any kind but done)
    std::string wifi_kind_;   // its kind: auto, waiting, list, password or done
    bool registered_ = false;
    bool stream_ = false;
    Clock::time_point last_press_{};

    void settle();            // choose Ready, Setup or Offline when no call is going
    bool in_call() const;
    bool guarded(Clock::time_point now) const;
};

// Printable ASCII only; anything else becomes '?'. At most `max` characters.
std::string clean(std::string_view text, std::size_t max);

}  // namespace oled
