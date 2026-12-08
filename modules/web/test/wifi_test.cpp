// Tests for the Wi-Fi screen's steps (src/wifi.h).
#include "wifi.h"

#include <cstdio>

using namespace web;
using Kind = WifiView::Kind;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

// "Home" and "Cafe" as hex
static const char* kHome = "NETWORK 486f6d65 -40 secured";
static const char* kCafe = "NETWORK 43616665 -70 open";

int main() {
    // a first start: scan, then the list with what was found
    {
        WifiFlow f;
        CHECK(f.start() == "SCAN" && f.view().kind == Kind::Waiting);
        f.event(kHome);
        f.event(kCafe);
        f.event("garbage");
        f.event("NETWORK 486f6d6 -40 secured");     // odd hex
        f.event("NETWORK 486f6d65 x secured");      // bad signal
        f.event("NETWORK 486f6d65 -40 weird");
        f.event("SCAN_END");
        auto v = f.view();
        CHECK(v.kind == Kind::List && v.seconds == 15);
        CHECK(v.items.size() == 5);  // saved, two found, scan again, skip
        CHECK(v.items[0].key == "keep" && v.items[1].label == "Home" && v.items[2].label == "Cafe (open)");
        CHECK(v.items[3].key == "scan" && v.items[4].key == "skip");
        f.event("NEED_NETWORK");                     // nothing saved: no entry, no countdown
        v = f.view();
        CHECK(v.items.size() == 4 && v.seconds == 0 && v.items[0].label == "Home");
        // an open network connects at once
        CHECK(f.choose("43616665") == std::optional<std::string>("CONNECT 43616665"));
        CHECK(f.view().kind == Kind::Waiting && f.view().title == "Connecting to Cafe");
        f.event("CONNECTED");
        CHECK(f.view().kind == Kind::Done);
        CHECK(!f.event("SCAN_END").has_value() && f.view().kind == Kind::Done);
    }
    // a secured network: a password screen, a short password, then the connection
    {
        WifiFlow f;
        f.event(kHome);
        f.event("SCAN_END");
        CHECK(!f.choose("486f6d65").has_value());
        CHECK(f.view().kind == Kind::Password && f.view().title == "Password for Home");
        CHECK(!f.password(std::string("short")).has_value() && f.view().kind == Kind::Password);
        CHECK(f.view().title.find("8 to 63") == 0);
        CHECK(!f.password(std::string("good pass\nword")).has_value());                  // a newline is never passed on
        CHECK(!f.password(std::string(64, 'z')).has_value());                              // 64 characters must be hex
        CHECK(!f.password(std::string(65, 'a')).has_value());
        CHECK(f.password(std::string("pass word 1")) == std::optional<std::string>("CONNECT 486f6d65 pass word 1"));
        CHECK(f.view().kind == Kind::Waiting);
        f.event("FAILED wrong password");
        CHECK(f.view().kind == Kind::List && f.view().title == "Could not connect: wrong password");
        f.choose("486f6d65");
        CHECK(f.password(std::string(64, 'a')).has_value());                               // a 64-digit key is fine
        f.event("FAILED x");
        f.choose("486f6d65");
        CHECK(!f.password(std::nullopt).has_value() && f.view().kind == Kind::List);       // back to the list
    }
    // the list's commands
    {
        WifiFlow f;
        f.event("SCAN_END");
        CHECK(f.expired() == std::optional<std::string>("USE_SAVED"));                     // the countdown ran out
        WifiFlow g;
        g.event(kHome);
        g.event("SCAN_END");
        CHECK(g.choose("scan") == std::optional<std::string>("SCAN"));
        CHECK(g.view().kind == Kind::Waiting);
        g.event("SCAN_END");
        CHECK(g.view().items.size() == 3);                                                 // saved, scan, skip: the old list is gone
        CHECK(!g.choose("skip").has_value() && g.view().kind == Kind::Done);
        CHECK(!g.choose("keep").has_value());                                              // not in a list any more
    }
    // an enrolled device: the saved network unasked
    {
        WifiFlow f = WifiFlow::saved_first();
        CHECK(f.start() == "USE_SAVED" && f.view().kind == Kind::Auto);
        f.event("CONNECTED");
        CHECK(f.view().kind == Kind::Done);
    }
    {   // nothing saved: a scan instead
        WifiFlow f = WifiFlow::saved_first();
        CHECK(f.event("NEED_NETWORK") == std::optional<std::string>("SCAN"));
        CHECK(f.view().kind == Kind::Waiting);
        f.event(kHome);
        f.event("SCAN_END");
        CHECK(f.view().kind == Kind::List && f.view().title == "Choose a Wi-Fi network" && f.view().items.size() == 3);
    }
    {   // the saved network fails: a scan, and the reason is shown
        WifiFlow f = WifiFlow::saved_first();
        CHECK(f.event("FAILED no answer") == std::optional<std::string>("SCAN"));
        f.event("SCAN_END");
        CHECK(f.view().title == "Could not connect: no answer");
    }
    {   // a press while connecting: the list once the attempt ends
        WifiFlow f = WifiFlow::saved_first();
        f.interrupt();
        CHECK(f.view().title == "Opening the Wi-Fi list");
        CHECK(f.event("CONNECTED") == std::optional<std::string>("SCAN"));
        CHECK(f.view().kind == Kind::Waiting);
    }
    // no wifi service, or the helper is gone: carry on
    {
        WifiFlow f;
        f.event("ERROR no wifi service");
        CHECK(f.view().kind == Kind::Done);
        WifiFlow g;
        g.closed();
        CHECK(g.view().kind == Kind::Done);
    }
    // a name with control bytes and a quote, in JSON
    {
        WifiFlow f;
        f.event("NETWORK 61220a62 -50 open");   // a"\nb
        f.event("SCAN_END");
        const std::string j = to_json(f.view());
        CHECK(j.find("\"kind\":\"list\"") != std::string::npos);
        CHECK(j.find("a\\\"\xC2\xB7" "b (open)") != std::string::npos);
        CHECK(j.find('\n') == std::string::npos);
    }
    std::printf("failures: %d\n", failures);
    return failures ? 1 : 0;
}
