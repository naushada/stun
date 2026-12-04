#include "turn_server.h"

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
        // No path and stdin is piped/redirected: read the config from stdin,
        // unless it is empty (e.g. a detached /dev/null) -> default file.
        std::string source = read_stdin();
        ok = (source.find_first_not_of(" \t\n\r") == std::string::npos)
                 ? cfg.load_file("turn.lua")
                 : cfg.load_source("stdin", source);
    } else {
        ok = cfg.load_file("turn.lua");
    }
    if (!ok) {
        STUN_LOG_ERROR("turn", "config error: %s", cfg.error().c_str());
        return 1;
    }

    // No built-in credentials: a missing file loads as an empty config, which
    // must not start an open relay with a well-known password.
    const std::string username = cfg.string("username").value_or("");
    const std::string password = cfg.string("password").value_or("");
    if (username.empty() || password.empty()) {
        STUN_LOG_ERROR("turn", "config requires 'username' and 'password' "
                               "(is the config path right?)");
        return 1;
    }

    stun::turn::server::TurnConfig config;
    config.realm = cfg.string("realm").value_or("stun");
    config.username = username;
    config.password = password;
    config.relay_address = cfg.string("relay_address").value_or("127.0.0.1");
    config.port = static_cast<uint16_t>(cfg.integer("port").value_or(3478));
    config.tls_port = static_cast<uint16_t>(cfg.integer("tls_port").value_or(5349));
    config.tls_cert = cfg.string("tls_cert").value_or("");
    config.tls_key = cfg.string("tls_key").value_or("");

    stun::turn::server::TurnServer server(std::move(config));
    return server.run();
}
