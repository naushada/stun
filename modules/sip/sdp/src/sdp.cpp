#include "sdp.h"

#include <sstream>

namespace sip::sdp {

namespace {

bool starts_with(const std::string& line, const char* prefix) {
    return line.rfind(prefix, 0) == 0;
}

// Strip a single trailing '\r' left by CRLF line endings.
void trim_cr(std::string& line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
}

}  // namespace

std::string build_offer(const std::string& addr, int port) {
    std::ostringstream os;
    os << "v=0\r\n"
       << "o=- 0 0 IN IP4 " << addr << "\r\n"
       << "s=-\r\n"
       << "c=IN IP4 " << addr << "\r\n"
       << "t=0 0\r\n"
       << "m=audio " << port << " RTP/AVP 0\r\n"
       << "a=rtpmap:0 PCMU/8000\r\n";
    return os.str();
}

bool parse_answer(const std::string& sdp, std::string& addr, int& port) {
    std::string found_addr;
    int found_port = 0;
    bool have_addr = false;
    bool have_port = false;

    std::istringstream in(sdp);
    std::string line;
    while (std::getline(in, line)) {
        trim_cr(line);
        if (starts_with(line, "c=IN IP4 ")) {
            found_addr = line.substr(9);  // strlen("c=IN IP4 ")
            have_addr = true;
        } else if (starts_with(line, "m=audio ")) {
            std::istringstream tokens(line);
            std::string media;
            int media_port = 0;
            std::string proto;
            tokens >> media >> media_port >> proto;
            if (media == "m=audio") {
                found_port = media_port;
                have_port = true;
            }
        }
    }

    if (!have_addr || !have_port) return false;
    addr = found_addr;
    port = found_port;
    return true;
}

}  // namespace sip::sdp
