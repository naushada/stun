#include "turn_server.h"

#include "lua_config.h"

#include "log.h"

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

    std::string config_path = (argc > 1) ? argv[1] : "turn.lua";

    framework::LuaConfig cfg;
    bool ok = (config_path == "-") ? cfg.load_source("stdin", read_stdin())
                                   : cfg.load_file(config_path);
    if (!ok) {
        STUN_LOG_ERROR("turn", "config error: %s", cfg.error().c_str());
        return 1;
    }

    stun::turn::server::TurnConfig config;
    config.realm = cfg.string("realm").value_or("stun");
    config.username = cfg.string("username").value_or("user");
    config.password = cfg.string("password").value_or("secret");
    config.relay_address = cfg.string("relay_address").value_or("127.0.0.1");
    config.port = static_cast<uint16_t>(cfg.integer("port").value_or(3478));
    config.tls_port = static_cast<uint16_t>(cfg.integer("tls_port").value_or(5349));
    config.tls_cert = cfg.string("tls_cert").value_or("");
    config.tls_key = cfg.string("tls_key").value_or("");

    stun::turn::server::TurnServer server(std::move(config));
    return server.run();
}
