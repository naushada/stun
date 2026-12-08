#include "control_protocol.h"
#include <string>
#include <vector>

namespace sip::control {
namespace {

// Through unsigned char: char is signed on some targets.
bool is_control(char c) {
    const auto b = static_cast<unsigned char>(c);
    return b < 0x20 || b == 0x7F;
}

bool valid_username(std::string_view user) {
    if (user.empty() || user.size() > kMaxCredential) return false;
    for (char c : user) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '+' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool generated_password(std::string_view p) {
    if (p.size() < 8 || p.size() > kMaxCredential) return false;
    for (char c : p) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            return false;
    }
    return true;
}

bool valid_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxName || name.front() == ' ' || name.back() == ' ')
        return false;
    for (char c : name) {
        if (c < ' ' || c > '~' || c == '"' || c == '\\') return false;
    }
    return true;
}

std::optional<Command> parse_enrol(std::string_view rest) {
    std::string_view word[3];
    for (auto& w : word) {
        const std::size_t space = rest.find(' ');
        if (space == std::string_view::npos) return std::nullopt;
        w = rest.substr(0, space);
        rest.remove_prefix(space + 1);
    }
    if (!valid_username(word[0]) || !generated_password(word[1]) ||
        !generated_password(word[2]) || !valid_name(rest)) {
        return std::nullopt;
    }
    return Command{CommandType::Enrol, {}, std::string(word[0]), std::string(word[1]),
                   std::string(word[2]), std::string(rest)};
}

std::optional<Command> parse_account(std::string_view rest) {
    const std::size_t space = rest.find(' ');
    if (space == std::string_view::npos) return std::nullopt;
    const std::string_view user = rest.substr(0, space);
    const std::string_view password = rest.substr(space + 1);
    if (!valid_username(user) || password.empty() || password.size() > kMaxCredential) {
        return std::nullopt;
    }
    for (char c : password) {
        if (c < ' ' || c > '~') return std::nullopt;
    }
    return Command{CommandType::Account, {}, std::string(user), std::string(password)};
}

}  // namespace

std::optional<Command> parse_command(std::string_view line) {
    if (line == "HANGUP") {
        return Command{CommandType::Hangup, {}};
    }
    if (line.substr(0, 8) == "ACCOUNT ") {
        return parse_account(line.substr(8));
    }
    if (line.substr(0, 6) == "ENROL ") {
        return parse_enrol(line.substr(6));
    }
    if (line == "ANSWER") {
        return Command{CommandType::Answer};
    }
    if (line == "DECLINE") {
        return Command{CommandType::Decline};
    }
    if (line == "CONFIRMED") {
        return Command{CommandType::Confirmed};
    }
    if (line == "QUIT") {
        return Command{CommandType::Quit, {}};
    }
    if (line.size() > kMaxLine || line.substr(0, 9) != "CALL sip:" || line.size() == 9) {
        return std::nullopt;
    }
    const std::string_view uri = line.substr(5);
    for (char c : uri) {
        if (c == ' ' || is_control(c)) {
            return std::nullopt;
        }
    }
    return Command{CommandType::Call, std::string(uri)};
}

std::string format_event(const Event& event) {
    std::string result;
    switch (event.type) {
        case EventType::Registered:
            result = "REGISTERED";
            break;
        case EventType::RegisterFailed:
            result = "REGISTER_FAILED " + std::to_string(event.code);
            break;
        case EventType::Ringing:
            result = "RINGING";
            break;
        case EventType::Connected:
            result = "CONNECTED";
            break;
        case EventType::NeedAccount:
            result = "NEED_ACCOUNT";
            break;
        case EventType::Ended:
            result = "ENDED ";
            break;
        case EventType::Error:
            result = "ERROR ";
            break;
        case EventType::Device:
            result = "DEVICE ";
            break;
        case EventType::Incoming:
            result = "INCOMING ";
            break;
    }

    if (event.type == EventType::Ended || event.type == EventType::Error ||
        event.type == EventType::Device ||
        event.type == EventType::Incoming) {
        std::string text = event.text;
        if (text.empty()) {
            text = "unknown";
        }
        // Replace control bytes with spaces
        for (char& c : text) {
            if (is_control(c)) {
                c = ' ';
            }
        }
        // Truncate to fit within kMaxLine
        std::size_t max_len = kMaxLine - result.size();
        if (text.size() > max_len) {
            // Find the last valid UTF-8 character boundary
            std::size_t trunc_len = max_len;
            while (trunc_len > 0 && (static_cast<unsigned char>(text[trunc_len]) & 0xC0) == 0x80) {
                --trunc_len;
            }
            text.resize(trunc_len);
        }
        result += text;
    }

    result += '\n';
    return result;
}

std::vector<Line> LineSplitter::feed(std::string_view chunk) {
    std::vector<Line> lines;
    for (char c : chunk) {
        if (c == '\n') {
            lines.push_back(Line{pending_, overflow_});  // pending_ is empty on overflow
            pending_.clear();
            overflow_ = false;
        } else if (!overflow_) {
            if (pending_.size() == kMaxLine) {
                overflow_ = true;
                pending_.clear();
            } else {
                pending_.push_back(c);
            }
        }
    }
    return lines;
}

}  // namespace sip::control
