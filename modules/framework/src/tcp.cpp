#include "tcp.h"

#include <event2/buffer.h>
#include <event2/bufferevent_ssl.h>

#include <openssl/ssl.h>

#include <arpa/inet.h>

#include <utility>

namespace framework {

// --- TcpConnection ----------------------------------------------------------

void TcpConnection::read_trampoline(struct bufferevent* bev, void* ctx) {
    auto* self = static_cast<TcpConnection*>(ctx);
    struct evbuffer* input = bufferevent_get_input(bev);
    size_t len = evbuffer_get_length(input);
    if (len == 0) return;
    std::vector<uint8_t> buf(len);
    evbuffer_remove(input, buf.data(), len);
    // Copy the callback: it may erase (and destroy) `self` while running.
    auto cb = self->read_cb_;
    if (cb) cb(*self, buf.data(), buf.size());
}

void TcpConnection::event_trampoline(struct bufferevent*, short events, void* ctx) {
    auto* self = static_cast<TcpConnection*>(ctx);
    // Copy the callback: it may erase (and destroy) `self` while running.
    auto cb = self->event_cb_;
    if (cb) cb(*self, events);
}

TcpConnection::TcpConnection(struct event_base* base, evutil_socket_t fd) {
    bev_ = bufferevent_socket_new(base, fd, BEV_OPT_CLOSE_ON_FREE);
    init();
}

TcpConnection::TcpConnection(struct event_base* base, SSL_CTX* ssl_ctx, evutil_socket_t fd) {
    SSL* ssl = SSL_new(ssl_ctx);
    if (!ssl) return;  // caller owns and closes fd on failure
    SSL_set_fd(ssl, fd);
    SSL_set_accept_state(ssl);
    bev_ = bufferevent_openssl_socket_new(base, fd, ssl, BUFFEREVENT_SSL_ACCEPTING,
                                          BEV_OPT_CLOSE_ON_FREE);
    if (!bev_) SSL_free(ssl);  // caller owns and closes fd on failure
    init();
}

void TcpConnection::init() {
    if (bev_) {
        bufferevent_setcb(bev_, read_trampoline, nullptr, event_trampoline, this);
        bufferevent_enable(bev_, EV_READ);
    }
}

TcpConnection::~TcpConnection() {
    if (bev_) bufferevent_free(bev_);
}

void TcpConnection::set_callbacks(ReadCallback read, EventCallback event) {
    read_cb_ = std::move(read);
    event_cb_ = std::move(event);
}

void TcpConnection::write(const void* data, size_t len) {
    if (bev_) bufferevent_write(bev_, data, len);
}

void TcpConnection::write(const std::vector<uint8_t>& data) {
    write(data.data(), data.size());
}

void TcpConnection::close() {
    if (bev_) {
        bufferevent_free(bev_);
        bev_ = nullptr;
    }
}

evutil_socket_t TcpConnection::fd() const {
    return bev_ ? bufferevent_getfd(bev_) : -1;
}

bool TcpConnection::valid() const {
    return bev_ != nullptr;
}

// --- TcpListener ------------------------------------------------------------

void TcpListener::accept_trampoline(struct evconnlistener*, evutil_socket_t fd,
                                    struct sockaddr* addr, int len, void* ctx) {
    auto* self = static_cast<TcpListener*>(ctx);
    auto cb = self->accept_cb_;  // copy: callback may destroy the listener
    if (cb) cb(fd, addr, static_cast<socklen_t>(len));
}

TcpListener::TcpListener(struct event_base* base, uint16_t port, int backlog) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    listener_ = evconnlistener_new_bind(base, accept_trampoline, this,
                                        LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE,
                                        backlog, reinterpret_cast<sockaddr*>(&addr),
                                        sizeof(addr));
}

TcpListener::~TcpListener() {
    if (listener_) evconnlistener_free(listener_);
}

void TcpListener::set_accept_callback(AcceptCallback cb) {
    accept_cb_ = std::move(cb);
}

bool TcpListener::valid() const {
    return listener_ != nullptr;
}

uint16_t TcpListener::port() const {
    if (!listener_) return 0;
    evutil_socket_t fd = evconnlistener_get_fd(listener_);
    sockaddr_storage ss{};
    socklen_t slen = sizeof(ss);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&ss), &slen) != 0) return 0;
    if (ss.ss_family == AF_INET)
        return ntohs(reinterpret_cast<sockaddr_in*>(&ss)->sin_port);
    if (ss.ss_family == AF_INET6)
        return ntohs(reinterpret_cast<sockaddr_in6*>(&ss)->sin6_port);
    return 0;
}

}  // namespace framework
