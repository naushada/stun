// tcp.h — buffered TCP connection + listener over libevent bufferevent and
// evconnlistener. Reserved for stream transports (the guard rail's TCP/TLS).

#pragma once

#include <event2/bufferevent.h>
#include <event2/listener.h>
#include <event2/util.h>

#include <netinet/in.h>
#include <sys/socket.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

typedef struct ssl_ctx_st SSL_CTX;  // OpenSSL (global namespace)

namespace framework {

// A buffered TCP connection (libevent bufferevent). Takes ownership of `fd`.
class TcpConnection {
public:
    using ReadCallback = std::function<void(TcpConnection&, const uint8_t*, size_t)>;
    using EventCallback = std::function<void(TcpConnection&, short)>;

    TcpConnection(struct event_base* base, evutil_socket_t fd);
    // TLS server-side connection: wraps `fd` in a bufferevent_openssl.
    TcpConnection(struct event_base* base, SSL_CTX* ssl_ctx, evutil_socket_t fd);
    ~TcpConnection();
    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    void set_callbacks(ReadCallback read, EventCallback event);
    void write(const void* data, size_t len);
    void write(const std::vector<uint8_t>& data);
    void close();

    evutil_socket_t fd() const;
    bool valid() const;

private:
    void init();

    static void read_trampoline(struct bufferevent* bev, void* ctx);
    static void event_trampoline(struct bufferevent* bev, short events, void* ctx);

    struct bufferevent* bev_ = nullptr;
    ReadCallback read_cb_;
    EventCallback event_cb_;
};

// A TCP listener (libevent evconnlistener), bound to INADDR_ANY.
class TcpListener {
public:
    using AcceptCallback =
        std::function<void(evutil_socket_t fd, const sockaddr*, socklen_t)>;

    TcpListener(struct event_base* base, uint16_t port, int backlog = 128);
    ~TcpListener();
    TcpListener(const TcpListener&) = delete;
    TcpListener& operator=(const TcpListener&) = delete;

    void set_accept_callback(AcceptCallback cb);
    bool valid() const;
    uint16_t port() const;  // bound port, or 0 if invalid

private:
    static void accept_trampoline(struct evconnlistener*, evutil_socket_t fd,
                                  struct sockaddr* addr, int len, void* ctx);

    struct evconnlistener* listener_ = nullptr;
    AcceptCallback accept_cb_;
};

}  // namespace framework
