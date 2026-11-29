#include "event_loop.h"
#include "tcp.h"

#include <event2/util.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <string>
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

void test_connection_read() {
    framework::EventLoop loop;

    int sv[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    evutil_make_socket_nonblocking(sv[0]);

    std::vector<uint8_t> received;
    framework::TcpConnection conn(loop.base(), sv[0]);
    CHECK(conn.valid());
    conn.set_callbacks(
        [&](framework::TcpConnection&, const uint8_t* d, size_t n) {
            received.insert(received.end(), d, d + n);
        },
        [](framework::TcpConnection&, short) {});

    write(sv[1], "hello", 5);
    loop.run_for(std::chrono::milliseconds(100));

    CHECK(received == std::vector<uint8_t>({'h', 'e', 'l', 'l', 'o'}));
    close(sv[1]);
}

void test_connection_write() {
    framework::EventLoop loop;

    int sv[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    evutil_make_socket_nonblocking(sv[0]);
    evutil_make_socket_nonblocking(sv[1]);

    framework::TcpConnection conn(loop.base(), sv[0]);
    conn.set_callbacks([](framework::TcpConnection&, const uint8_t*, size_t) {},
                       [](framework::TcpConnection&, short) {});

    conn.write("world", 5);
    loop.run_for(std::chrono::milliseconds(100));

    char buf[16] = {0};
    ssize_t n = recv(sv[1], buf, sizeof(buf), 0);
    CHECK(n == 5 && std::string(buf, static_cast<size_t>(n)) == "world");
    close(sv[1]);
}

void test_listener_accept() {
    framework::EventLoop loop;
    framework::TcpListener listener(loop.base(), 0);
    CHECK(listener.valid());

    int accepted_fd = -1;
    listener.set_accept_callback([&](evutil_socket_t fd, const sockaddr*, socklen_t) {
        accepted_fd = fd;
        evutil_closesocket(fd);
    });

    uint16_t port = listener.port();
    CHECK(port != 0);

    int client = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    CHECK(connect(client, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);

    loop.run_for(std::chrono::milliseconds(200));
    CHECK(accepted_fd >= 0);
    close(client);
}

}  // namespace

int main() {
    test_connection_read();
    test_connection_write();
    test_listener_accept();

    if (failures == 0) {
        std::printf("All tcp tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
