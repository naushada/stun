#include "stun_client.h"

#include "log.h"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    logging::init_from_env();

    stun::client::Server server = stun::client::parse_server(
        (argc > 1) ? argv[1] : "stun.l.google.com:19302", "19302");

    auto endpoint = stun::client::query_reflexive_address(server.host, server.port);
    if (!endpoint) return 1;

    std::cout << endpoint->address << ":" << endpoint->port << "\n";
    return 0;
}
