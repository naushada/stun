#include "control_protocol.h"

#include <cstdio>
#include <string>

using namespace sip::control;

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_valid_commands() {
    auto c = parse_command("CALL sip:bob@example.com:5080");
    CHECK(c && c->type == CommandType::Call && c->uri == "sip:bob@example.com:5080");
    c = parse_command("HANGUP");
    CHECK(c && c->type == CommandType::Hangup && c->uri.empty());
    c = parse_command("QUIT");
    CHECK(c && c->type == CommandType::Quit && c->uri.empty());
}

void test_invalid_commands() {
    const char* bad[] = {"", " ", "CALL", "CALL ", "CALL sip:", "CALL bob",
                         "CALL  sip:bob@h", "CALL sip:bob@h ", "CALL sip:a b",
                         "CALL sips:bob@h", "call sip:bob@h", "CALLsip:bob@h",
                         " HANGUP", "HANGUP ", "HANGUP now", "QUIT\r", "hangup",
                         "CALL sip:bob@h\r", "CALL sip:bo\tb@h", "CALL sip:b\x7f",
                         "CALL sip:bob@h\nQUIT", "DANCE"};
    for (const char* line : bad) {
        if (parse_command(line)) std::printf("accepted: [%s]\n", line);
        CHECK(!parse_command(line));
    }
    CHECK(!parse_command(std::string_view("QUIT\0", 5)));
    CHECK(!parse_command(std::string_view("CALL sip:a\0b", 12)));
}

void test_account_command() {
    auto c = parse_command("ACCOUNT alice s3cret");
    CHECK(c && c->type == CommandType::Account && c->username == "alice" && c->password == "s3cret");
    // the password is the rest of the line, spaces and all
    c = parse_command("ACCOUNT a.b_c+d-1  two  words ");
    CHECK(c && c->username == "a.b_c+d-1" && c->password == " two  words ");
    c = parse_command("ACCOUNT u " + std::string(64, '~'));
    CHECK(c && c->password.size() == 64);
    CHECK(parse_command("ACCOUNT " + std::string(64, 'u') + " p"));

    const std::string bad[] = {
        "ACCOUNT", "ACCOUNT ", "ACCOUNT alice", "ACCOUNT alice ", "ACCOUNT  alice p",
        "ACCOUNT al@ce p", "ACCOUNT al:ce p", "ACCOUNT al;ce p", "ACCOUNT al\"ce p",
        "ACCOUNT " + std::string(65, 'u') + " p", "ACCOUNT u " + std::string(65, 'p'),
        "ACCOUNT u p\r", "ACCOUNT u p\tq", "ACCOUNT u p\x7f", "ACCOUNT u \xc3\xa9",
        "account u p"};
    for (const std::string& line : bad) {
        if (parse_command(line)) std::printf("accepted: [%s]\n", line.c_str());
        CHECK(!parse_command(line));
    }
}

void test_incoming_call() {
    auto c = parse_command("ANSWER");
    CHECK(c && c->type == CommandType::Answer);
    c = parse_command("DECLINE");
    CHECK(c && c->type == CommandType::Decline);
    for (const char* bad : {"ANSWER ", "answer", "DECLINE now", " DECLINE", "ANSWER\r", "ACCEPT"})
        CHECK(!parse_command(bad));
    CHECK(format_event({EventType::Incoming, 0, "sip:bob@h Bob Smith"}) ==
          "INCOMING sip:bob@h Bob Smith\n");
    CHECK(format_event({EventType::Incoming, 0, "sip:a@h x\nCONNECTED"}) ==
          "INCOMING sip:a@h x CONNECTED\n");
    CHECK(format_event({EventType::Incoming, 0, ""}) == "INCOMING unknown\n");
}

void test_enrol_commands() {
    auto c = parse_command("ENROL 10000000a1b2c3d4 sipPass123 listPass456 Front desk (2)");
    CHECK(c && c->type == CommandType::Enrol && c->username == "10000000a1b2c3d4");
    CHECK(c && c->password == "sipPass123" && c->list_password == "listPass456");
    CHECK(c && c->name == "Front desk (2)");
    CHECK(parse_command("ENROL u abcdefgh ABCDEFGH x"));
    CHECK(parse_command("ENROL u " + std::string(64, 'a') + " " + std::string(64, 'b') + " " +
                        std::string(32, 'n')));
    c = parse_command("CONFIRMED");
    CHECK(c && c->type == CommandType::Confirmed);

    const std::string bad[] = {
        "ENROL", "ENROL ", "ENROL u", "ENROL u abcdefgh", "ENROL u abcdefgh ABCDEFGH",
        "ENROL u abcdefgh ABCDEFGH ", "ENROL u short ABCDEFGH n", "ENROL u abcdefgh short n",
        "ENROL u abc:efgh ABCDEFGH n", "ENROL u abcdefgh ABC EFGH", "ENROL u@h abcdefgh ABCDEFGH n",
        "ENROL u  abcdefgh ABCDEFGH n", "ENROL u abcdefgh ABCDEFGH  n",
        "ENROL u abcdefgh ABCDEFGH n ", "ENROL u abcdefgh ABCDEFGH a\"b",
        "ENROL u abcdefgh ABCDEFGH a\\b", "ENROL u abcdefgh ABCDEFGH a\tb",
        "ENROL u abcdefgh ABCDEFGH " + std::string(33, 'n'),
        "ENROL u " + std::string(65, 'a') + " ABCDEFGH n", "CONFIRMED ", "CONFIRMED x"};
    for (const std::string& line : bad) {
        if (parse_command(line)) std::printf("accepted: [%s]\n", line.c_str());
        CHECK(!parse_command(line));
    }
}

void test_command_length() {
    const std::string ok = "CALL sip:" + std::string(kMaxLine - 9, 'a');
    CHECK(ok.size() == kMaxLine);
    CHECK(parse_command(ok).has_value());
    CHECK(!parse_command(ok + "a").has_value());
}

void test_events() {
    CHECK(format_event({EventType::Registered, 0, ""}) == "REGISTERED\n");
    CHECK(format_event({EventType::RegisterFailed, 503, ""}) == "REGISTER_FAILED 503\n");
    CHECK(format_event({EventType::Ringing, 0, ""}) == "RINGING\n");
    CHECK(format_event({EventType::Connected, 0, ""}) == "CONNECTED\n");
    CHECK(format_event({EventType::NeedAccount, 0, "x"}) == "NEED_ACCOUNT\n");
    CHECK(format_event({EventType::Device, 0, "listPass456 - Front desk"}) ==
          "DEVICE listPass456 - Front desk\n");
    CHECK(format_event({EventType::Ended, 0, "peer hung up"}) == "ENDED peer hung up\n");
    CHECK(format_event({EventType::Error, 0, "no microphone"}) == "ERROR no microphone\n");
    // fields that do not belong to the event type are ignored
    CHECK(format_event({EventType::Ringing, 7, "x"}) == "RINGING\n");
}

void test_event_text_is_one_line() {
    CHECK(format_event({EventType::Error, 0, "a\nCONNECTED\r\tb\x7f"}) ==
          "ERROR a CONNECTED  b \n");
    CHECK(format_event({EventType::Error, 0, std::string("a\0b", 3)}) == "ERROR a b\n");
    CHECK(format_event({EventType::Ended, 0, ""}) == "ENDED unknown\n");
    CHECK(format_event({EventType::Error, 0, ""}) == "ERROR unknown\n");
}

void test_event_truncation() {
    const std::string line = format_event({EventType::Error, 0, std::string(2000, 'x')});
    CHECK(line.size() == kMaxLine + 1);
    CHECK(line == "ERROR " + std::string(kMaxLine - 6, 'x') + "\n");

    // 505 bytes of ASCII leave 1 byte: a 2, 3 or 4 byte character must not be split
    const std::string head(kMaxLine - 7, 'x');
    for (const char* ch : {"\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80"}) {
        CHECK(format_event({EventType::Error, 0, head + ch}) == "ERROR " + head + "\n");
    }
    // a character that ends exactly at the limit is kept
    const std::string fits = std::string(kMaxLine - 8, 'x') + "\xc3\xa9";
    CHECK(format_event({EventType::Error, 0, fits + "tail"}) == "ERROR " + fits + "\n");
}

void test_splitter() {
    LineSplitter s;
    CHECK(s.feed("").empty());
    CHECK(s.feed("HAN").empty());
    auto lines = s.feed("GUP\nQUIT\n\nCAL");
    CHECK(lines.size() == 3);
    if (lines.size() == 3) {
        CHECK(lines[0].text == "HANGUP" && !lines[0].too_long);
        CHECK(lines[1].text == "QUIT");
        CHECK(lines[2].text.empty() && !lines[2].too_long);
    }
    lines = s.feed("L x\n");
    CHECK(lines.size() == 1 && lines[0].text == "CALL x");
}

void test_splitter_long_lines() {
    LineSplitter s;
    auto lines = s.feed(std::string(kMaxLine, 'a') + "\n");
    CHECK(lines.size() == 1 && !lines[0].too_long && lines[0].text.size() == kMaxLine);

    lines = s.feed(std::string(kMaxLine + 1, 'a') + "\nQUIT\n");
    CHECK(lines.size() == 2);
    if (lines.size() == 2) {
        CHECK(lines[0].too_long && lines[0].text.empty());
        CHECK(!lines[1].too_long && lines[1].text == "QUIT");
    }

    // spread over many chunks: reported once, then normal service resumes
    for (int i = 0; i < 100; ++i) CHECK(s.feed(std::string(100, 'b')).empty());
    lines = s.feed("tail\nHANGUP\n");
    CHECK(lines.size() == 2);
    if (lines.size() == 2) {
        CHECK(lines[0].too_long && lines[0].text.empty());
        CHECK(lines[1].text == "HANGUP");
    }
}

}  // namespace

int main() {
    test_valid_commands();
    test_invalid_commands();
    test_account_command();
    test_enrol_commands();
    test_incoming_call();
    test_command_length();
    test_events();
    test_event_text_is_one_line();
    test_event_truncation();
    test_splitter();
    test_splitter_long_lines();
    if (failures == 0) std::printf("control protocol: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
