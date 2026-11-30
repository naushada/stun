// sdp.h — minimal SDP offer/answer helpers (one PCMU audio stream).

#pragma once

#include <string>

namespace sip::sdp {

// Build a minimal SDP offer advertising one PCMU (RTP/AVP 0) audio stream on
// `addr`:`port`. Suitable as an INVITE body.
std::string build_offer(const std::string& addr, int port);

// Parse a minimal SDP answer, extracting the connection address (c=) and the
// audio media port (m=audio). Returns false if either is missing.
bool parse_answer(const std::string& sdp, std::string& addr, int& port);

}  // namespace sip::sdp
