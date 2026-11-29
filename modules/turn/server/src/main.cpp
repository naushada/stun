#include "turn_server.h"

#include "log.h"

#include <cstdlib>
#include <string>

namespace {

const char* env_or(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return (value != nullptr && *value != '\0') ? value : fallback;
}

}  // namespace

int main(int argc, char** argv) {
    logging::init_from_env();

    uint16_t port =
        (argc > 1) ? static_cast<uint16_t>(std::strtoul(argv[1], nullptr, 10)) : 3478;
    std::string relay_address = (argc > 2) ? argv[2] : "127.0.0.1";

    std::string realm = env_or("TURN_REALM", "stun");
    std::string username = env_or("TURN_USERNAME", "user");
    std::string password = env_or("TURN_PASSWORD", "secret");

    stun::turn::server::TurnServer server(relay_address, port, realm, username, password);
    return server.run();
}
