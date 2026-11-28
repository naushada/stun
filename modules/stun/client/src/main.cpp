#include "stun_client.h"

#include "log.h"

#include <iostream>
#include <string>

namespace {

struct Server {
    std::string host;
    std::string port;
};

// Parse "host:port", "[v6]:port", or a bare host (default port applied).
Server parse_server(const std::string& arg, const std::string& default_port) {
    if (!arg.empty() && arg.front() == '[') {
        auto close = arg.find(']');
        if (close != std::string::npos) {
            std::string port = default_port;
            if (close + 1 < arg.size() && arg[close + 1] == ':')
                port = arg.substr(close + 2);
            return {arg.substr(1, close - 1), port};
        }
    }
    auto colon = arg.rfind(':');
    if (colon != std::string::npos && arg.find(':') == colon)
        return {arg.substr(0, colon), arg.substr(colon + 1)};
    return {arg, default_port};
}

}  // namespace

int main(int argc, char** argv) {
    logging::init_from_env();

    Server server = parse_server((argc > 1) ? argv[1] : "stun.l.google.com:19302", "19302");

    auto endpoint = stun::client::query_reflexive_address(server.host, server.port);
    if (!endpoint) return 1;

    std::cout << endpoint->address << ":" << endpoint->port << "\n";
    return 0;
}
