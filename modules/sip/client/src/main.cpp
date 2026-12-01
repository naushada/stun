#include "sip_client.h"

#include "lua_config.h"

#include "log.h"

#include <unistd.h>

#include <iostream>
#include <iterator>
#include <string>
#include <utility>

namespace {

std::string read_stdin() {
    return std::string(std::istreambuf_iterator<char>(std::cin),
                       std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char** argv) {
    logging::init_from_env();

    framework::LuaConfig cfg;
    bool ok;
    if (argc > 1) {
        std::string path = argv[1];
        ok = (path == "-") ? cfg.load_source("stdin", read_stdin())
                           : cfg.load_file(path);
    } else if (!isatty(STDIN_FILENO)) {
        std::string source = read_stdin();
        ok = (source.find_first_not_of(" \t\n\r") == std::string::npos)
                 ? cfg.load_file("sip.lua")
                 : cfg.load_source("stdin", source);
    } else {
        ok = cfg.load_file("sip.lua");
    }
    if (!ok) {
        SIP_LOG_ERROR("sip", "config error: %s", cfg.error().c_str());
        return 1;
    }

    sip::client::Config config;
    config.from = cfg.string("from").value_or("");
    config.registrar = cfg.string("registrar").value_or("");
    config.contact = cfg.string("contact").value_or("");
    config.local_url = cfg.string("local_url").value_or("");
    config.media_addr = cfg.string("media_addr").value_or("127.0.0.1");
    config.stun_server = cfg.string("stun_server").value_or("");
    config.stun_enabled = cfg.boolean("stun_enabled").value_or(false);

    if (config.from.empty() || config.registrar.empty()) {
        SIP_LOG_ERROR("sip", "config requires 'from' and 'registrar'");
        return 1;
    }

    sip::client::SipClient client(std::move(config));
    if (!client.valid()) {
        SIP_LOG_ERROR("sip", "failed to create SIP UA");
        return 1;
    }

    std::string action = (argc > 2) ? argv[2] : "register";

    if (action == "message") {
        if (argc < 5) {
            SIP_LOG_ERROR("sip", "usage: sip-client <config> message <to> <body>");
            return 1;
        }
        return client.message(argv[3], argv[4]) ? 0 : 1;
    }

    if (action == "call") {
        if (argc < 4) {
            SIP_LOG_ERROR("sip", "usage: sip-client <config> call <to>");
            return 1;
        }
        return client.call(argv[3]) ? 0 : 1;
    }

    if (action == "answer") {
        // Wait for an incoming call, answer it, and run until BYE.
        return client.answer() ? 0 : 1;
    }

    if (action == "register") {
        return client.run() ? 0 : 1;
    }

    SIP_LOG_ERROR("sip", "unknown action '%s' (register|message|call|answer)", action.c_str());
    return 1;
}
