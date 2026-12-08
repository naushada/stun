// Tests for the enrolment logic (src/enrol.h): the flow of a new device, a lost
// reply, a refused code, a reset device, and what a server reply must look like.
#include "enrol.h"

#include <cstdio>
#include <string>

using namespace web;
using std::chrono::seconds;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

static const std::string kSerial = "10000000abcd1234";
static const std::string kJson =
    "{\"name\": \"Kitchen\", \"sip_username\": \"10000000abcd1234\", \"sip_password\": \"sippassword1\","
    " \"list_user\": \"10000000abcd1234\", \"list_password\": \"listpassword1\"}";

static ServerResult enrolled() { return read_enrol_reply(kSerial, kJson); }
static ServerResult failed() { return from_http(false, 0, "", "", kSerial, false); }

int main() {
    // codes and serials
    CHECK(valid_code("kmwfzrtqbn"));
    CHECK(!valid_code("kmwfzrtqbi") && !valid_code("kmwfzrtqbl") && !valid_code("kmwfzrtqbo"));
    CHECK(!valid_code("kmwfzrtqb") && !valid_code("KMWFZRTQBN") && !valid_code("kmwfzrtqb1"));
    CHECK(valid_serial(kSerial) && !valid_serial("xyz") && !valid_serial("10000000ABCD1234"));
    CHECK(enrol_body(kSerial, "kmwfzrtqbn") == "{\"serial\": \"10000000abcd1234\", \"code\": \"kmwfzrtqbn\"}");
    CHECK(enrol_body(kSerial, "bad").empty() && enrol_body("zz", "kmwfzrtqbn").empty());
    CHECK(confirm_body(kSerial, "sippassword1") != "" && confirm_body(kSerial, "short").empty());

    // replies
    CHECK(enrolled().kind == ServerResult::Kind::Enrolled && enrolled().logins.name == "Kitchen");
    CHECK(read_enrol_reply(kSerial, "{}").kind == ServerResult::Kind::Failed);
    CHECK(read_enrol_reply(kSerial, "not json").kind == ServerResult::Kind::Failed);
    CHECK(read_enrol_reply("10000000abcd9999", kJson).kind == ServerResult::Kind::Failed);  // another serial
    CHECK(read_enrol_reply(kSerial, kJson + " x").kind == ServerResult::Kind::Failed);
    CHECK(read_enrol_reply(kSerial, std::string(5000, ' ') + kJson).kind == ServerResult::Kind::Failed);
    CHECK(from_http(true, 403, "", "", kSerial, false).kind == ServerResult::Kind::Refused);
    CHECK(from_http(true, 500, "", "", kSerial, false).kind == ServerResult::Kind::Failed);
    CHECK(from_http(true, 200, "", "", kSerial, true).kind == ServerResult::Kind::Confirmed);
    auto w = from_http(true, 429, "30", "", kSerial, false);
    CHECK(w.kind == ServerResult::Kind::Wait && w.wait == seconds(30));
    CHECK(from_http(true, 429, "soon", "", kSerial, false).wait == seconds(60));
    CHECK(from_http(false, 0, "", "", kSerial, false).kind == ServerResult::Kind::Failed);

    // a new device: NEED_ACCOUNT, a code, logins, ENROL, DEVICE, CONFIRMED
    {
        EnrolFlow f;
        CHECK(f.status() == EnrolFlow::Status::Checking);
        CHECK(f.line("NEED_ACCOUNT").empty());
        CHECK(f.status() == EnrolFlow::Status::NeedCode);
        CHECK(f.code("nonsense").empty() && f.message() != "");          // wrong form: nothing is sent
        auto s = f.code("kmwfzrtqbn");
        CHECK(s.size() == 1 && s[0].kind == Step::Kind::Enrol && s[0].text == "kmwfzrtqbn");
        CHECK(f.status() == EnrolFlow::Status::Working);
        CHECK(f.code("kmwfzrtqbn").empty());                             // not asked now
        s = f.enrol_result(enrolled());
        CHECK(s.size() == 1 && s[0].kind == Step::Kind::Send);
        CHECK(s[0].text == "ENROL 10000000abcd1234 sippassword1 listpassword1 Kitchen");
        f.sent(s[0].text);
        s = f.line("DEVICE listpassword1 sippassword1 Kitchen");
        CHECK(s.size() == 1 && s[0].kind == Step::Kind::Confirm && s[0].text == "sippassword1");
        CHECK(f.line("DEVICE listpassword1 sippassword1 Kitchen").empty());  // already confirming
        s = f.confirm_result(from_http(true, 200, "", "", kSerial, true));
        CHECK(s.size() == 1 && s[0].text == "CONFIRMED");
        CHECK(f.status() == EnrolFlow::Status::Enrolled);
    }
    // a lost reply: the server is not reached, the same code is tried again with a longer wait
    {
        EnrolFlow f;
        f.line("NEED_ACCOUNT");
        f.code("kmwfzrtqbn");
        auto s = f.enrol_result(failed());
        CHECK(s.size() == 1 && s[0].kind == Step::Kind::Enrol && s[0].delay == seconds(5) && s[0].text == "kmwfzrtqbn");
        s = f.enrol_result(failed());
        CHECK(s[0].delay == seconds(10));
        for (int i = 0; i < 10; ++i) s = f.enrol_result(failed());
        CHECK(s[0].delay == seconds(300));                               // never longer than 5 minutes
        s = f.enrol_result(from_http(true, 429, "45", "", kSerial, false));
        CHECK(s[0].delay == seconds(45) && f.message() == "The server asks to wait");
    }
    // a refused code asks again at once
    {
        EnrolFlow f;
        f.line("NEED_ACCOUNT");
        f.code("kmwfzrtqbn");
        CHECK(f.enrol_result(from_http(true, 403, "", "", kSerial, false)).empty());
        CHECK(f.status() == EnrolFlow::Status::NeedCode && f.message() == "Code not accepted");
    }
    // the client cannot register with the new logins: ENROL is sent again, once per failure
    {
        EnrolFlow f;
        f.line("NEED_ACCOUNT");
        f.code("kmwfzrtqbn");
        f.enrol_result(enrolled());
        auto s = f.line("REGISTER_FAILED 408");
        CHECK(s.size() == 1 && s[0].kind == Step::Kind::Send && s[0].delay == seconds(5));
        CHECK(f.line("REGISTER_FAILED 408").empty());                    // one resend at a time
        f.sent(s[0].text);
        s = f.line("ERROR no route");
        CHECK(s.size() == 1 && s[0].delay == seconds(10));
    }
    // a device that was saved before: DEVICE with "-", registered
    {
        EnrolFlow f;
        CHECK(f.line("DEVICE listpassword1 - Kitchen").empty());
        CHECK(f.status() == EnrolFlow::Status::Enrolled);
        CHECK(f.line("REGISTERED").empty() && f.status() == EnrolFlow::Status::Enrolled);
        // revoked: the registration is refused, a code is asked for; a later REGISTERED means it works again
        CHECK(f.line("REGISTER_FAILED 403").empty());
        CHECK(f.status() == EnrolFlow::Status::NeedCode && f.message() == "Login refused");
        f.line("REGISTERED");
        CHECK(f.status() == EnrolFlow::Status::Enrolled);
    }
    // a device that is reset while it confirms
    {
        EnrolFlow f;
        f.line("DEVICE listpassword1 sippassword1 Kitchen");
        CHECK(f.confirm_result(from_http(true, 403, "", "", kSerial, true)).empty());
        CHECK(f.status() == EnrolFlow::Status::NeedCode && f.message() == "This device has been reset");
    }
    // a login but no device saved with it, and no login at all
    {
        EnrolFlow f;
        f.line("REGISTERED");
        CHECK(f.status() == EnrolFlow::Status::NeedCode);
        EnrolFlow g;
        g.line("REGISTER_FAILED 401");
        CHECK(g.status() == EnrolFlow::Status::NeedCode);
    }
    // lines that mean nothing
    {
        EnrolFlow f;
        CHECK(f.line("REGISTERED extra").empty() && f.status() == EnrolFlow::Status::Checking);
        CHECK(f.line("REGISTER_FAILED x").empty() && f.line("REGISTER_FAILED 12345").empty());
        CHECK(f.line("DEVICE short - n").empty() && f.line("DEVICE").empty());
        CHECK(f.status() == EnrolFlow::Status::Checking);
    }
    std::printf("failures: %d\n", failures);
    return failures ? 1 : 0;
}
