// control_protocol.h — line protocol between the softphone UI and the SIP
// client (see softphone/SPEC.md). Pure text handling: no I/O, no threads.

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sip::control {

// Longest line accepted or produced, in bytes, NOT counting the '\n'.
constexpr std::size_t kMaxLine = 512;
// Longest username and password in ACCOUNT.
constexpr std::size_t kMaxCredential = 64;

// Longest device name in ENROL.
constexpr std::size_t kMaxName = 32;

enum class CommandType { Call, Hangup, Quit, Account, Enrol, Confirmed, Answer, Decline };

struct Command {
    CommandType type;
    std::string uri{};  // Call only; empty otherwise
    std::string username{};  // Account and Enrol
    std::string password{};  // Account and Enrol; never log it
    std::string list_password{};  // Enrol only; never log it
    std::string name{};  // Enrol only
};

// Parse one line, given without its '\n'. Accepted forms, exactly:
//   "CALL <uri>"   "HANGUP"   "QUIT"   "ACCOUNT <username> <password>"
// Keywords are case-sensitive and words are separated by exactly one space.
// <uri> starts with "sip:", has at least one byte after it, and holds no space
// and no control byte (0x00-0x1F, 0x7F). <username> is 1 to kMaxCredential of
// A-Z a-z 0-9 . _ + -. <password> is the rest of the line: 1 to kMaxCredential
// printable ASCII characters, spaces included.
// "CONFIRMED" and "ENROL <username> <password> <list-password> <name>" are for
// enrolled devices (softphone/ENROLLMENT.md): both passwords are 8 to
// kMaxCredential letters and digits; <name> is the rest of the line, 1 to
// kMaxName printable ASCII characters without " or \, no space at either end.
// "ANSWER" and "DECLINE" are for an incoming call that is ringing.
// Lines longer than kMaxLine are
// rejected. Anything else returns std::nullopt.
std::optional<Command> parse_command(std::string_view line);

enum class EventType { Registered, RegisterFailed, Ringing, Connected, Ended, Error, NeedAccount, Device, Incoming };

struct Event {
    EventType type;
    int code = 0;      // RegisterFailed only
    std::string text;  // Ended, Error and Device only
};

// Format an event as one line ending in '\n':
//   "REGISTERED"  "REGISTER_FAILED <code>"  "RINGING"  "CONNECTED"
//   "ENDED <text>"  "ERROR <text>"  "NEED_ACCOUNT"
//   "DEVICE <text>"  (text: "<list-password> <sip-password or -> <name>")
//   "INCOMING <text>"  (text: "<sip-uri>" or "<sip-uri> <caller name>"; show it as text only)
// In <text> every control byte (0x00-0x1F, 0x7F) becomes a space, so the result
// is always exactly one line. Empty text is written as "unknown". Text is cut so
// the line (without '\n') is at most kMaxLine bytes, never splitting a UTF-8
// character.
std::string format_event(const Event& event);

struct Line {
    std::string text;       // without '\n'; empty if too_long
    bool too_long = false;  // the line exceeded kMaxLine and was discarded
};

// Reassembles lines from arbitrary chunks read from a pipe.
class LineSplitter {
public:
    // Return the lines completed by this chunk, in order. An unfinished line is
    // kept for later calls. A line longer than kMaxLine is reported once, with
    // too_long set, when its '\n' arrives; memory use stays bounded meanwhile.
    std::vector<Line> feed(std::string_view chunk);

private:
    std::string pending_;
    bool overflow_ = false;
};

}  // namespace sip::control
