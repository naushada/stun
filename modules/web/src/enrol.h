// Enrolment for the web bridge (softphone/ENROLLMENT.md): the device trades its
// serial number and the activation code for its logins. This is the logic only:
// no I/O, no libevent. It is told what happened and answers with what to do next.
// It follows softphone/ui/src/softphone/EnrolFlow.java and Enrolment.java.
#pragma once

#include <chrono>
#include <string>
#include <vector>

namespace web {

struct Logins {
    std::string name;
    std::string user;           // the SIP and list user name: the serial
    std::string sip_password;
    std::string list_password;
};

// What the server (or the failure to reach it) said.
struct ServerResult {
    enum class Kind { Enrolled, Confirmed, Refused, Wait, Failed };
    Kind kind = Kind::Failed;
    std::chrono::seconds wait{0};   // Wait: send nothing for this long
    std::string reason;             // Failed: for the screen
    Logins logins;                  // Enrolled
};

// Something to do after a delay.
struct Step {
    enum class Kind { Enrol, Confirm, Send };
    Kind kind;
    std::chrono::seconds delay{0};
    std::string text;               // Enrol: the code. Confirm: the SIP password. Send: a line for the client
};

bool valid_serial(const std::string& s);    // 8 to 32 lowercase hex digits
bool valid_code(const std::string& s);      // 10 letters, without i, l and o

// The body of a POST /enrol or /confirm, or "" if an argument is not usable.
std::string enrol_body(const std::string& serial, const std::string& code);
std::string confirm_body(const std::string& serial, const std::string& sip_password);

// A 200 reply of /enrol: flat JSON of plain strings. Failed if it is not usable.
ServerResult read_enrol_reply(const std::string& serial, const std::string& json);

// The answer to a request, from its HTTP status. `ok` is false when curl failed.
ServerResult from_http(bool ok, int status, const std::string& retry_after, const std::string& body,
                       const std::string& serial, bool confirming);

class EnrolFlow {
public:
    enum class Status { Checking, NeedCode, Working, Enrolled };

    Status status() const { return status_; }
    const std::string& message() const { return message_; }  // why, for the screen; may be empty

    // The user typed a code. Only taken while one is asked for.
    std::vector<Step> code(const std::string& entered);
    std::vector<Step> enrol_result(const ServerResult& r);
    std::vector<Step> confirm_result(const ServerResult& r);
    // A Send step has been carried out.
    void sent(const std::string& line);
    // One line the SIP client wrote (NEED_ACCOUNT, REGISTERED, REGISTER_FAILED n, ERROR text, DEVICE ...).
    std::vector<Step> line(const std::string& from_client);

private:
    enum class Phase { None, Enrolling, Registering, Confirming };

    std::vector<Step> device(const std::string& text);
    std::vector<Step> resend(const std::string& why);
    std::string enrol_line() const;
    std::chrono::seconds wait_for(const ServerResult& r);
    std::chrono::seconds back_off();
    void enter(Phase next);
    void need_code(const std::string& why);
    void enrolled();

    Status status_ = Status::Checking;
    Phase phase_ = Phase::None;
    std::string message_;
    std::string code_;              // memory only
    Logins logins_;                 // memory only
    bool have_logins_ = false;
    std::string sip_password_;
    std::chrono::seconds retry_{0};
    bool resend_due_ = false;
    bool refused_login_ = false;    // NeedCode only because of a 401/403
};

}  // namespace web
