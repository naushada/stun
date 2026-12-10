// The library API end to end: start, talk the line protocol over its two
// descriptors, stop, and start again.
#include "sip_phone.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

using namespace std::chrono_literals;

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        const std::string g = (got), w = (want);                             \
        if (g != w) {                                                        \
            std::printf("FAIL %s:%d: got [%s], want [%s]\n", __FILE__,       \
                        __LINE__, g.c_str(), w.c_str());                     \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

// One event line (without the newline), "" on timeout, "<eof>" at end of file.
std::string read_line(int fd, std::chrono::milliseconds timeout = 5s) {
    std::string line;
    const auto end = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            end - std::chrono::steady_clock::now());
        if (left.count() <= 0) return "";
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, static_cast<int>(left.count())) <= 0) return "";
        char c;
        const ssize_t n = ::read(fd, &c, 1);
        if (n == 0) return "<eof>";
        if (n < 0) return "";
        if (c == '\n') return line;
        line += c;
    }
}

bool send_line(int fd, const std::string& line) {
    const std::string text = line + "\n";
    return ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
}

// A UDP port nobody is using now.
int free_udp_port() {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    if (fd < 0 || ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        if (fd >= 0) ::close(fd);
        return 5099;
    }
    ::close(fd);
    return ntohs(addr.sin_port);
}

// No saved login: the client reports NEED_ACCOUNT without contacting any server.
std::string write_config(const std::string& dir) {
    const std::string path = dir + "/sip.lua";
    std::ofstream out(path);
    out << "return {\n"
           "  from = \"sip:127.0.0.1\",\n"
           "  registrar = \"sip:127.0.0.1:9\",\n"
           "  account_file = \"" << dir << "/account.lua\",\n"
           "  local_url = \"sip:127.0.0.1:" << free_udp_port() << ";transport=udp\",\n"
           "  audio_device = \"null\",\n"
           "}\n";
    return path;
}

void test_talk_and_stop(const std::string& config) {
    sip_phone* phone = sip_phone_start(config.c_str());
    CHECK(phone != nullptr);
    if (!phone) return;
    CHECK(sip_phone_command_fd(phone) >= 0);
    CHECK(sip_phone_event_fd(phone) >= 0);

    CHECK_EQ(read_line(sip_phone_event_fd(phone)), "NEED_ACCOUNT");

    CHECK(send_line(sip_phone_command_fd(phone), "NOT_A_COMMAND"));
    const std::string answer = read_line(sip_phone_event_fd(phone));
    CHECK(answer.rfind("ERROR", 0) == 0);

    sip_phone_stop(phone);
}

void test_start_again(const std::string& config) {
    // nothing is left over from the first run
    sip_phone* phone = sip_phone_start(config.c_str());
    CHECK(phone != nullptr);
    if (!phone) return;
    CHECK_EQ(read_line(sip_phone_event_fd(phone)), "NEED_ACCOUNT");
    sip_phone_stop(phone);
}

void test_stop_ends_the_event_stream(const std::string& config) {
    sip_phone* phone = sip_phone_start(config.c_str());
    CHECK(phone != nullptr);
    if (!phone) return;
    CHECK_EQ(read_line(sip_phone_event_fd(phone)), "NEED_ACCOUNT");
    CHECK(send_line(sip_phone_command_fd(phone), "QUIT"));
    // the client quits on its own, and the reader then sees end of file
    CHECK_EQ(read_line(sip_phone_event_fd(phone)), "<eof>");
    sip_phone_stop(phone);  // after the client has gone: must not hang or crash
}

void test_bad_input(const std::string& dir) {
    CHECK(sip_phone_start(nullptr) == nullptr);
    CHECK(sip_phone_start((dir + "/missing.lua").c_str()) == nullptr);

    const std::string no_registrar = dir + "/bad.lua";
    std::ofstream(no_registrar) << "return { from = \"sip:127.0.0.1\" }\n";
    CHECK(sip_phone_start(no_registrar.c_str()) == nullptr);

    CHECK(sip_phone_command_fd(nullptr) == -1);
    CHECK(sip_phone_event_fd(nullptr) == -1);
    sip_phone_stop(nullptr);  // ignored
}

}  // namespace

int main() {
    char dir_template[] = "/tmp/sip-phone-test-XXXXXX";
    const char* dir = ::mkdtemp(dir_template);
    if (!dir) return 1;
    const std::string base = dir;

    const std::string config = write_config(base);
    test_talk_and_stop(config);
    test_start_again(config);
    test_stop_ends_the_event_stream(config);
    test_bad_input(base);

    std::remove((base + "/sip.lua").c_str());
    std::remove((base + "/bad.lua").c_str());
    ::rmdir(base.c_str());

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("sip-phone: all checks passed\n");
    return 0;
}
