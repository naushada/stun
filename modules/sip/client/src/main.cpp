#include "sip_client.h"

#include "config_loader.h"

#include "log.h"

#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

const char* kUsage =
    "usage: sip-client [options]\n"
    "\n"
    "options:\n"
    "  -c, --config <path>   Lua config file (default: sip.lua; '-' = stdin)\n"
    "  -a, --action <act>    register|message|call|answer|serve|control (default: serve)\n"
    "                        control: commands on stdin, events on stdout\n"
    "  -t, --to <uri>        destination for call/message\n"
    "  -b, --body <text>     message body\n"
    "  -h, --help            show this help\n";

// SIGINT/SIGTERM become a byte on a pipe that control mode watches.
int g_stop_write = -1;

void on_stop_signal(int) {
    const char byte = 1;
    if (::write(g_stop_write, &byte, 1) < 0) {
        // nothing useful to do in a signal handler
    }
}

int run_control(sip::client::SipClient& client, int events_fd) {
    int stop[2];
    if (::pipe(stop) != 0) return 1;
    ::fcntl(stop[1], F_SETFL, O_NONBLOCK);
    g_stop_write = stop[1];
    struct sigaction action {};
    action.sa_handler = on_stop_signal;
    ::sigemptyset(&action.sa_mask);
    ::sigaction(SIGINT, &action, nullptr);
    ::sigaction(SIGTERM, &action, nullptr);
    return client.control(STDIN_FILENO, events_fd, stop[0]) ? 0 : 1;
}

std::string read_stdin() {
    return std::string(std::istreambuf_iterator<char>(std::cin),
                       std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char** argv) {
    logging::init_from_env();

    std::string config_path = "sip.lua";
    std::string action = "serve";
    std::string to;
    std::string body;

    static std::vector<struct option> long_opts = {
        {"config", required_argument, nullptr, 'c'},
        {"action", required_argument, nullptr, 'a'},
        {"to",     required_argument, nullptr, 't'},
        {"body",   required_argument, nullptr, 'b'},
        {"help",   no_argument,       nullptr, 'h'}
    };

    int c;
    while ((c = getopt_long(argc, argv, "c:a:t:b:h", long_opts.data(), nullptr)) != -1) {
        switch (c) {
            case 'c': config_path = optarg; break;
            case 'a': action = optarg; break;
            case 't': to = optarg; break;
            case 'b': body = optarg; break;
            case 'h':
                std::fprintf(stderr, "%s", kUsage);
                return 0;
            default:
                std::fprintf(stderr, "%s", kUsage);
                return 1;
        }
    }

    // Only events may reach stdout in control mode: keep it on a private
    // descriptor and send whatever else is printed (libraries) to stderr.
    int events_fd = -1;
    if (action == "control") {
        if (config_path == "-") {
            SIP_LOG_ERROR("sip", "control reads commands from stdin: use a config file");
            return 1;
        }
        events_fd = ::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
        if (events_fd < 0 || ::dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 1;
    }

    auto loaded = (config_path == "-")
                      ? sip::client::load_config_source("stdin", read_stdin())
                      : sip::client::load_config_file(config_path);
    if (!loaded) return 1;
    sip::client::Config config = std::move(*loaded);

    sip::client::SipClient client(std::move(config));
    if (!client.valid()) {
        SIP_LOG_ERROR("sip", "failed to create SIP UA");
        return 1;
    }

    if (action == "control") {
        return run_control(client, events_fd);
    }
    if (action == "serve") {
        return client.serve() ? 0 : 1;
    }
    if (action == "register") {
        return client.run() ? 0 : 1;
    }
    if (action == "answer") {
        return client.answer() ? 0 : 1;
    }
    if (action == "call") {
        if (to.empty()) {
            SIP_LOG_ERROR("sip", "call requires --to <uri>");
            return 1;
        }
        return client.call(to) ? 0 : 1;
    }
    if (action == "message") {
        if (to.empty() || body.empty()) {
            SIP_LOG_ERROR("sip", "message requires --to <uri> and --body <text>");
            return 1;
        }
        return client.message(to, body) ? 0 : 1;
    }

    SIP_LOG_ERROR("sip", "unknown action '%s'", action.c_str());
    std::fprintf(stderr, "%s", kUsage);
    return 1;
}
