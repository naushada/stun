#include "turn_server.h"

#include "log.h"

#include <cstdlib>
#include <string>
#include <utility>

namespace {

const char* env_or(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return (value != nullptr && *value != '\0') ? value : fallback;
}

}  // namespace

int main(int argc, char** argv) {
    logging::init_from_env();

    stun::turn::server::TurnConfig config;
    config.port = (argc > 1) ? static_cast<uint16_t>(std::strtoul(argv[1], nullptr, 10)) : 3478;
    config.relay_address = (argc > 2) ? argv[2] : "127.0.0.1";
    config.realm = env_or("TURN_REALM", "stun");
    config.username = env_or("TURN_USERNAME", "user");
    config.password = env_or("TURN_PASSWORD", "secret");
    config.tls_port =
        static_cast<uint16_t>(std::strtoul(env_or("TURN_TLS_PORT", "5349"), nullptr, 10));
    config.tls_cert = env_or("TURN_TLS_CERT", "");
    config.tls_key = env_or("TURN_TLS_KEY", "");

    stun::turn::server::TurnServer server(std::move(config));
    return server.run();
}
