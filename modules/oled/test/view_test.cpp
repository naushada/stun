// Tests for what the OLED shows and what its buttons do (src/view.h).
#include <cstdio>
#include <string>
#include <vector>

#include "view.h"

using namespace oled;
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
#define CHECK_EQ(a, b)                                                                   \
    do {                                                                                  \
        const auto va = (a);                                                              \
        const auto vb = (b);                                                              \
        if (!(va == vb)) {                                                                \
            std::printf("FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);            \
            ++failures;                                                                   \
        }                                                                                 \
    } while (0)

const auto t0 = Clock::time_point{} + 100s;
const char* kPeers = "# the list\nsip:alice@h Alice\nsip:bob@h Bob Builder\nnot a peer\nsip:carol@h\n";

Model ready() {
    Model m;
    m.connected(true);
    m.event("WIFI {\"kind\":\"done\",\"title\":\"\",\"items\":[],\"seconds\":0}", t0);
    m.event("REGISTERED", t0);
    m.set_peers(kPeers);
    return m;
}
}  // namespace

int main() {
    // Before the stream is up, and while setting up
    Model m;
    CHECK(m.screen() == Screen::Offline && m.lines()[1] == "Connecting...");
    m.connected(true);
    CHECK(m.screen() == Screen::Setup);  // up, but not registered yet
    m.event("WIFI {\"kind\":\"list\",\"title\":\"Choose\"}", t0);
    CHECK(m.screen() == Screen::Setup && m.lines()[1] == "Wi-Fi not chosen");
    // A skips Wi-Fi while the list waits; a second press right after is held back
    auto skip = m.press(Button::A, t0);
    CHECK(skip.size() == 1 && skip[0] == "WIFI choose skip");
    CHECK(m.press(Button::A, t0).empty());
    CHECK(m.press(Button::Up, t0 + 5s).empty() && m.press(Button::B, t0 + 5s).empty());
    m.event("WIFI {\"kind\":\"auto\",\"title\":\"Connecting to Wi-Fi\"}", t0);
    CHECK(m.lines()[1] == "Connecting Wi-Fi...");
    CHECK(m.press(Button::A, t0 + 5s).empty());  // nothing to skip while it connects
    m.event("WIFI {\"kind\":\"password\"}", t0);
    CHECK(m.lines()[1] == "Wi-Fi password" && m.press(Button::A, t0 + 5s).empty());
    m.event("WIFI {\"kind\":\"list\"}", t0);
    m.event("WIFI {\"kind\":\"done\"}", t0);
    m.event("NEED_CODE Activation needed", t0);
    CHECK(m.screen() == Screen::Setup && m.lines()[1] == "Activation needed");
    m.event("ENROLLING Activating", t0);
    CHECK_EQ(m.lines()[1], std::string("Activating..."));
    m.event("REGISTERED", t0);
    CHECK(m.screen() == Screen::Ready);
    m.event("REGISTER_FAILED 403", t0);
    CHECK(m.screen() == Screen::Setup && m.lines()[1] == "Cannot register (403)");
    m.event("NEED_ACCOUNT", t0);
    CHECK_EQ(m.lines()[1], std::string("Login needed"));
    m.connected(false);
    CHECK(m.screen() == Screen::Offline);

    // The list
    m = ready();
    CHECK(m.screen() == Screen::Ready);
    auto lines = m.lines();
    CHECK(lines.size() == 4 && lines[0] == "Ready" && lines[1] == ">Alice" && lines[2] == " Bob Builder" &&
          lines[3] == " carol@h");
    CHECK(m.press(Button::Up, t0).empty() && m.selected() == 0);  // not past the top
    m.press(Button::Down, t0);
    m.press(Button::Down, t0);
    m.press(Button::Down, t0);
    CHECK(m.selected() == 2);  // not past the bottom
    m.press(Button::Up, t0);
    CHECK(m.lines()[2] == ">Bob Builder");
    // an empty list
    Model empty = ready();
    empty.set_peers("");
    CHECK(empty.lines()[1] == "No phones listed" && empty.press(Button::Select, t0 + 5s).empty());
    // a long list shows five rows with the chosen one in view
    std::string many;
    for (int i = 0; i < 12; ++i) many += "sip:p" + std::to_string(i) + "@h P" + std::to_string(i) + "\n";
    Model big = ready();
    big.set_peers(many);
    for (int i = 0; i < 9; ++i) big.press(Button::Down, t0);
    lines = big.lines();
    CHECK(lines.size() == 6);
    bool chosen_in_view = false;
    for (const auto& l : lines) chosen_in_view = chosen_in_view || l == ">P9";
    CHECK(chosen_in_view);
    // an address with a control byte is never listed (a command is one line)
    Model odd = ready();
    odd.set_peers("sip:bad\x01@h Bad\nsip:ok@h Ok\n");
    CHECK(odd.lines().size() == 2 && odd.lines()[1] == ">Ok");

    // Calling: Select or A places the call; B or Select ends it
    m = ready();
    auto cmds = m.press(Button::A, t0 + 5s);
    CHECK(cmds == std::vector<std::string>{"CALL sip:alice@h"});
    CHECK(m.screen() == Screen::Calling && m.lines()[1] == "Alice");
    CHECK(m.press(Button::Down, t0 + 5s).empty());                  // nothing moves in a call
    CHECK(m.press(Button::B, t0 + 5500ms).empty());                 // too soon after the last press
    CHECK(m.press(Button::B, t0 + 7s) == std::vector<std::string>{"HANGUP"});
    m.event("RINGING", t0 + 8s);
    CHECK(m.screen() == Screen::Ringing);
    m.event("CONNECTED", t0 + 9s);
    CHECK(m.screen() == Screen::Connected && m.lines()[0] == "In a call");
    CHECK(m.press(Button::A, t0 + 20s).empty());                    // A does not hang up
    CHECK(m.press(Button::Select, t0 + 20s) == std::vector<std::string>{"HANGUP"});
    m.event("ENDED hung up", t0 + 21s);
    CHECK(m.screen() == Screen::Ready && m.lines().back() == "Ended: hung up");
    m.press(Button::Down, t0 + 22s);  // choosing goes on after a call
    CHECK(m.selected() == 1);

    // Incoming: the caller's name, or the address when there is no name; A and B
    m = ready();
    m.event("INCOMING sip:carol@example.org Carol Smith", t0 + 10s);
    CHECK(m.screen() == Screen::Incoming);
    CHECK(m.lines() == (std::vector<std::string>{"Incoming call", "Carol Smith", "A: accept  B: decline"}));
    CHECK(m.press(Button::A, t0 + 10s + 300ms).empty());            // a press already on its way
    CHECK(m.press(Button::Select, t0 + 10s + 900ms).empty());
    CHECK(m.press(Button::A, t0 + 12s) == std::vector<std::string>{"ANSWER"});
    m = ready();
    m.event("INCOMING sip:carol@example.org", t0 + 10s);
    CHECK(m.lines()[1] == "carol@example.org");
    CHECK(m.press(Button::B, t0 + 10s + 100ms).empty());            // B is held back too
    CHECK(m.press(Button::B, t0 + 12s) == std::vector<std::string>{"DECLINE"});
    CHECK(m.press(Button::Up, t0 + 12s).empty());
    m.event("ENDED declined", t0 + 12s);
    CHECK(m.screen() == Screen::Ready);
    // a call nobody answered goes away
    m.event("INCOMING sip:x@y X", t0 + 30s);
    m.event("ENDED not answered", t0 + 60s);
    CHECK(m.screen() == Screen::Ready && m.lines().back() == "Ended: not answered");
    // a caller's name is text: markup and control bytes are harmless, other bytes are "?"
    m.event("INCOMING sip:x@y <b>Eve</b>\xC3\xA9", t0 + 70s);
    CHECK_EQ(m.lines()[1], std::string("<b>Eve</b>??"));
    // a very long name is cut
    m.event("INCOMING sip:x@y " + std::string(200, 'N'), t0 + 80s);
    CHECK(m.lines()[1].size() == 40);
    // while a call is up, a REGISTERED or a lost stream do not pretend it is over...
    m = ready();
    m.event("CONNECTED", t0 + 5s);
    m.event("REGISTERED", t0 + 6s);
    CHECK(m.screen() == Screen::Connected);
    // ... but a lost bridge means we do not know
    m.connected(false);
    CHECK(m.screen() == Screen::Offline);
    m.connected(true);
    m.event("REGISTERED", t0 + 8s);
    CHECK(m.screen() == Screen::Ready);

    // An error is a note, not a screen
    m = ready();
    m.event("ERROR no microphone", t0);
    CHECK(m.screen() == Screen::Ready && m.lines().back() == "Error: no microphone");

    // Every screen draws something, within the frame, and different screens differ
    Model r = ready();
    const Frame f_ready = r.render();
    Model i = ready();
    i.event("INCOMING sip:carol@h Carol", t0);
    const Frame f_in = i.render();
    Model o;
    const Frame f_off = o.render();
    CHECK(!f_ready.blank() && !f_in.blank() && !f_off.blank());
    CHECK(f_ready != f_in && f_in != f_off);
    CHECK(f_ready.pixel(0, 0) && f_ready.pixel(127, 0));            // the title bar is lit across
    CHECK(r.render() == f_ready);                                   // drawing is repeatable
    Model j = ready();
    j.press(Button::Down, t0);
    CHECK(j.render() != f_ready);                                   // moving the choice shows
    // The Ready screen shows what the buttons do on its last row, only when there is a phone to call
    auto last_row_lit = [](const Frame& f) {
        for (int y = 56; y < 64; ++y)
            for (int x = 0; x < 128; ++x)
                if (f.pixel(x, y)) return true;
        return false;
    };
    CHECK(last_row_lit(f_ready));
    CHECK(!last_row_lit(Model{}.render()));                         // offline: no hint
    CHECK(last_row_lit(f_in));                                      // incoming has its own hint there
    Model long_list = ready();
    for (int k = 0; k < 6; ++k) long_list.press(Button::Down, t0 + std::chrono::seconds(k));
    CHECK(last_row_lit(long_list.render()));
    // clean()
    CHECK_EQ(clean("abc", 2), std::string("ab"));
    CHECK_EQ(clean("a\nb", 9), std::string("a?b"));

    std::printf(failures ? "oled view: %d FAILED\n" : "oled view: all tests passed\n", failures);
    return failures ? 1 : 0;
}
