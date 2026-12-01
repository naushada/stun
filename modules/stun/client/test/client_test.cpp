#include "stun_client.h"
#include "stun_server.h"

#include "udp_socket.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cstdio>
#include <thread>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_binding_request() {
    stun::Message req = stun::client::make_binding_request();
    CHECK(req.type == stun::kBindingRequest);

    std::vector<uint8_t> bytes = req.encode();
    CHECK(bytes.size() == 20);  // a plain binding request has no attributes

    stun::Message decoded = stun::Message::decode(bytes);
    CHECK(decoded.transaction_id == req.transaction_id);
}

void test_mapped_address() {
    stun::Message response;
    response.type = stun::kBindingResponse;
    response.transaction_id = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    response.add_attribute(
        stun::kAttrXorMappedAddress,
        stun::encode_xor_mapped_address({"203.0.113.9", 40000}, response.transaction_id));

    auto endpoint = stun::client::mapped_address(response);
    CHECK(endpoint.has_value());
    if (endpoint) {
        CHECK(endpoint->address == "203.0.113.9");
        CHECK(endpoint->port == 40000);
    }
}

// Run a Binding request over a caller-supplied socket against a loopback STUN
// server, and verify the returned mapped address is the client socket's own
// address — i.e. STUN really used that socket, not a throwaway one.
void test_query_reflexive_from_socket() {
    // Loopback STUN server on an ephemeral port.
    framework::UdpSocket server(AF_INET);
    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    server_addr.sin_port = 0;
    CHECK(server.bind(reinterpret_cast<const sockaddr*>(&server_addr), sizeof(server_addr)));

    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    CHECK(server.local_address(reinterpret_cast<sockaddr*>(&bound), &blen));
    const uint16_t server_port = ntohs(bound.sin_port);

    // Client socket — simulates the RTP socket STUN must run on.
    framework::UdpSocket client(AF_INET);
    CHECK(client.bind(0));

    sockaddr_in cbound{};
    socklen_t cblen = sizeof(cbound);
    CHECK(client.local_address(reinterpret_cast<sockaddr*>(&cbound), &cblen));
    const uint16_t client_port = ntohs(cbound.sin_port);

    // Server thread: answer one binding request with the client's source addr.
    std::thread server_thread([&]() {
        uint8_t buf[2048];
        sockaddr_in from{};
        socklen_t flen = sizeof(from);
        ssize_t n = server.receive_from(reinterpret_cast<sockaddr*>(&from), &flen,
                                        buf, sizeof(buf));
        if (n <= 0) return;

        stun::Message request;
        try {
            request = stun::Message::decode(std::vector<uint8_t>(buf, buf + n));
        } catch (...) {
            return;
        }

        char addr[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &from.sin_addr, addr, sizeof(addr));
        stun::Endpoint client_ep{addr, ntohs(from.sin_port), stun::kFamilyIPv4};

        stun::Message response = stun::server::make_binding_response(request, client_ep);
        std::vector<uint8_t> resp = response.encode();
        server.send_to(reinterpret_cast<const sockaddr*>(&from), flen,
                       resp.data(), resp.size());
    });

    auto endpoint = stun::client::query_reflexive_address_from(
        client.fd(), "127.0.0.1", std::to_string(server_port));

    server_thread.join();

    CHECK(endpoint.has_value());
    if (endpoint) {
        CHECK(endpoint->address == "127.0.0.1");
        CHECK(endpoint->port == client_port);  // loopback maps 1:1
    }
}

}  // namespace

int main() {
    test_binding_request();
    test_mapped_address();
    test_query_reflexive_from_socket();

    if (failures == 0) {
        std::printf("All client tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
