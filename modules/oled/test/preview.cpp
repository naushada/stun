// oled-preview <directory>: writes one PNG of every screen, to see the layout on a computer
// without the bonnet. Not a test.
#include <cstdio>
#include <string>

#include "view.h"

using namespace oled;

static void save(const Model& m, const std::string& dir, const char* name) {
    const auto png = m.render().png(4);
    const std::string path = dir + "/" + name + ".png";
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(png.data(), 1, png.size(), f);
        std::fclose(f);
        std::printf("%s\n", path.c_str());
    }
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    const auto t = Clock::time_point{} + std::chrono::seconds(100);
    const char* peers = "sip:alice@h Alice\nsip:bob@h Bob Builder\nsip:carol@h Kitchen\nsip:d@h Front desk\nsip:e@h Hall\nsip:f@h Garage\n";
    Model m;
    save(m, dir, "1-offline");
    m.connected(true);
    m.event("WIFI {\"kind\":\"list\"}", t);
    save(m, dir, "2-wifi");
    m.event("WIFI {\"kind\":\"done\"}", t);
    m.event("NEED_CODE", t);
    save(m, dir, "3-activation");
    m.event("REGISTERED", t);
    m.set_peers(peers);
    m.press(Button::Down, t);
    m.press(Button::Down, t);
    save(m, dir, "4-ready");
    m.press(Button::Select, t + std::chrono::seconds(5));
    save(m, dir, "5-calling");
    m.event("CONNECTED", t);
    save(m, dir, "6-connected");
    m.event("ENDED hung up", t);
    save(m, dir, "7-ended");
    m.event("INCOMING sip:x@h Front desk entrance", t);
    save(m, dir, "8-incoming");
    return 0;
}
