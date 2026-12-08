#include "enrol.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>

namespace web {
namespace {

using std::chrono::seconds;

constexpr seconds kFirstRetry{5};
constexpr seconds kLongestRetry{300};

bool alnum(const std::string& s, std::size_t lo, std::size_t hi) {
    if (s.size() < lo || s.size() > hi) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) != 0; });
}

bool valid_name(const std::string& s) {  // what a name on the wheel may hold: printable ASCII, no quote or backslash
    if (s.empty() || s.size() > 32) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 0x20 && c <= 0x7e && c != '"' && c != '\\'; });
}

// {"a": "x", "b": "y"}: plain strings only, nothing to unescape.
bool flat_object(const std::string& t, std::map<std::string, std::string>& out) {
    std::size_t i = 0;
    auto space = [&] { while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i; };
    auto str = [&](std::string& s) {
        if (i >= t.size() || t[i] != '"') return false;
        ++i;
        const std::size_t start = i;
        while (i < t.size() && t[i] != '"') {
            const unsigned char c = t[i];
            if (c == '\\' || c < 0x20) return false;
            ++i;
        }
        if (i >= t.size()) return false;
        s = t.substr(start, i - start);
        ++i;
        return true;
    };
    space();
    if (i >= t.size() || t[i] != '{') return false;
    ++i;
    space();
    if (i < t.size() && t[i] == '}') { ++i; space(); return i == t.size(); }
    for (;;) {
        std::string key, value;
        space();
        if (!str(key)) return false;
        space();
        if (i >= t.size() || t[i] != ':') return false;
        ++i;
        space();
        if (!str(value)) return false;
        out[key] = value;
        space();
        if (i < t.size() && t[i] == ',') { ++i; continue; }
        if (i < t.size() && t[i] == '}') { ++i; space(); return i == t.size(); }
        return false;
    }
}

ServerResult failed(const std::string& why) {
    ServerResult r;
    r.kind = ServerResult::Kind::Failed;
    r.reason = why;
    return r;
}

}  // namespace

bool valid_serial(const std::string& s) {
    return s.size() >= 8 && s.size() <= 32 &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool valid_code(const std::string& s) {
    return s.size() == 10 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
               return c >= 'a' && c <= 'z' && c != 'i' && c != 'l' && c != 'o';
           });
}

std::string enrol_body(const std::string& serial, const std::string& code) {
    if (!valid_serial(serial) || !valid_code(code)) return "";
    return "{\"serial\": \"" + serial + "\", \"code\": \"" + code + "\"}";
}

std::string confirm_body(const std::string& serial, const std::string& sip_password) {
    if (!valid_serial(serial) || !alnum(sip_password, 8, 64)) return "";
    return "{\"serial\": \"" + serial + "\", \"sip_password\": \"" + sip_password + "\"}";
}

ServerResult read_enrol_reply(const std::string& serial, const std::string& json) {
    std::map<std::string, std::string> m;
    if (json.size() > 4096 || !flat_object(json, m)) return failed("the server's reply is not usable");
    const std::string name = m["name"], sip = m["sip_password"], list = m["list_password"];
    if (!valid_name(name) || m["sip_username"] != serial || m["list_user"] != serial || !alnum(sip, 8, 64) ||
        !alnum(list, 8, 64))
        return failed("the server's reply is not usable");
    ServerResult r;
    r.kind = ServerResult::Kind::Enrolled;
    r.logins = Logins{name, serial, sip, list};
    return r;
}

ServerResult from_http(bool ok, int status, const std::string& retry_after, const std::string& body,
                       const std::string& serial, bool confirming) {
    ServerResult r;
    if (!ok || status == 0) return failed("cannot reach the server");
    if (status == 200) {
        if (confirming) {
            r.kind = ServerResult::Kind::Confirmed;
            return r;
        }
        return read_enrol_reply(serial, body);
    }
    if (status == 403) {
        r.kind = ServerResult::Kind::Refused;
        return r;
    }
    if (status == 429) {
        long s = 60;
        if (!retry_after.empty() && retry_after.size() <= 5 &&
            std::all_of(retry_after.begin(), retry_after.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
            s = std::atol(retry_after.c_str());
        r.kind = ServerResult::Kind::Wait;
        r.wait = seconds(std::max(1L, s));
        return r;
    }
    return failed("the server answered " + std::to_string(status));
}

// ---- the flow -------------------------------------------------------------------

std::vector<Step> EnrolFlow::code(const std::string& entered) {
    if (status_ != Status::NeedCode) return {};
    if (!valid_code(entered)) {
        message_ = "A code is 10 letters, without i, l or o";
        return {};
    }
    code_ = entered;
    enter(Phase::Enrolling);
    return {Step{Step::Kind::Enrol, seconds{0}, code_}};
}

std::vector<Step> EnrolFlow::enrol_result(const ServerResult& r) {
    if (phase_ != Phase::Enrolling) return {};
    if (r.kind == ServerResult::Kind::Enrolled) {
        logins_ = r.logins;
        have_logins_ = true;
        code_.clear();
        enter(Phase::Registering);
        return {Step{Step::Kind::Send, seconds{0}, enrol_line()}};
    }
    if (r.kind == ServerResult::Kind::Refused) {
        need_code("Code not accepted");
        return {};
    }
    return {Step{Step::Kind::Enrol, wait_for(r), code_}};
}

std::vector<Step> EnrolFlow::confirm_result(const ServerResult& r) {
    if (phase_ != Phase::Confirming) return {};
    if (r.kind == ServerResult::Kind::Confirmed) {
        enrolled();
        return {Step{Step::Kind::Send, seconds{0}, "CONFIRMED"}};
    }
    if (r.kind == ServerResult::Kind::Refused) {
        need_code("This device has been reset");
        return {};
    }
    return {Step{Step::Kind::Confirm, wait_for(r), sip_password_}};
}

void EnrolFlow::sent(const std::string& line) {
    if (line.compare(0, 6, "ENROL ") == 0) resend_due_ = false;
}

std::vector<Step> EnrolFlow::line(const std::string& l) {
    const std::string word = l.substr(0, l.find(' '));
    const std::string rest = l.size() > word.size() ? l.substr(word.size() + 1) : "";
    if (word == "DEVICE") return device(rest);
    if (word == "NEED_ACCOUNT" && l == word) {
        if (status_ == Status::Checking || status_ == Status::Enrolled) need_code("");
    } else if (word == "REGISTERED" && l == word) {
        if (status_ == Status::Checking) {
            need_code("");  // a login, but no device saved with it
        } else if (status_ == Status::NeedCode && refused_login_) {
            enrolled();
        }
    } else if (word == "REGISTER_FAILED") {
        if (rest.empty() || rest.size() > 4 ||
            !std::all_of(rest.begin(), rest.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
            return {};
        const int code = std::atoi(rest.c_str());
        if (phase_ == Phase::Registering) return resend("registration failed (" + rest + ")");
        if (status_ == Status::Checking) {
            need_code("");
        } else if (status_ == Status::Enrolled && (code == 401 || code == 403)) {
            need_code("Login refused");
            refused_login_ = true;
        }
    } else if (word == "ERROR" && !rest.empty()) {
        if (phase_ == Phase::Registering) return resend(rest);
    }
    return {};
}

// DEVICE <list-password> <sip-password or -> <name>
std::vector<Step> EnrolFlow::device(const std::string& text) {
    const std::size_t a = text.find(' ');
    const std::size_t b = a == std::string::npos ? a : text.find(' ', a + 1);
    if (b == std::string::npos) return {};
    const std::string list = text.substr(0, a), sip = text.substr(a + 1, b - a - 1), name = text.substr(b + 1);
    if (!alnum(list, 8, 64) || !(sip == "-" || alnum(sip, 8, 64)) || name.empty()) return {};
    have_logins_ = false;
    if (sip == "-") {
        enrolled();
        return {};
    }
    const bool confirming = phase_ == Phase::Confirming && sip_password_ == sip;
    sip_password_ = sip;
    enter(Phase::Confirming);
    if (confirming) return {};
    return {Step{Step::Kind::Confirm, seconds{0}, sip_password_}};
}

// one resend at a time: the client may report more than one failure
std::vector<Step> EnrolFlow::resend(const std::string& why) {
    if (resend_due_) return {};
    resend_due_ = true;
    const seconds delay = back_off();
    message_ = "Trying again: " + why;
    return {Step{Step::Kind::Send, delay, enrol_line()}};
}

std::string EnrolFlow::enrol_line() const {
    return "ENROL " + logins_.user + " " + logins_.sip_password + " " + logins_.list_password + " " + logins_.name;
}

seconds EnrolFlow::wait_for(const ServerResult& r) {
    if (r.kind == ServerResult::Kind::Wait) {
        message_ = "The server asks to wait";
        return r.wait;
    }
    message_ = "Trying again: " + (r.kind == ServerResult::Kind::Failed ? r.reason : std::string("no answer"));
    return back_off();
}

seconds EnrolFlow::back_off() {
    retry_ = retry_.count() == 0 ? kFirstRetry : retry_ * 2;
    if (retry_ > kLongestRetry) retry_ = kLongestRetry;
    return retry_;
}

void EnrolFlow::enter(Phase next) {
    status_ = Status::Working;
    phase_ = next;
    message_.clear();
    retry_ = seconds{0};
    resend_due_ = false;
    refused_login_ = false;
}

void EnrolFlow::need_code(const std::string& why) {
    enter(Phase::None);
    status_ = Status::NeedCode;
    message_ = why;
    code_.clear();
    logins_ = Logins{};
    have_logins_ = false;
    sip_password_.clear();
}

void EnrolFlow::enrolled() {
    enter(Phase::None);
    status_ = Status::Enrolled;
    logins_ = Logins{};
    have_logins_ = false;
    sip_password_.clear();
}

}  // namespace web
