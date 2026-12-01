// stun_client.h — client-side helpers for the STUN core.

#pragma once

#include "stun.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace stun::client {

// A host/port pair, e.g. the STUN server address.
struct Server {
    std::string host;
    std::string port;
};

// Parse "host:port", "[v6]:port", or a bare host (default port applied).
Server parse_server(const std::string& arg, const std::string& default_port);

// Build a Binding request with a fresh random transaction id.
Message make_binding_request();

// Extract the reflexive/mapped address from a successful Binding response.
std::optional<Endpoint> mapped_address(const Message& response);

// Query a STUN server and return the client's reflexive (mapped) address, or
// std::nullopt on failure (the reason is logged). The response wait is bounded
// by `timeout`.
std::optional<Endpoint> query_reflexive_address(
    const std::string& host, const std::string& port,
    std::chrono::milliseconds timeout = std::chrono::seconds(5));

// Like query_reflexive_address, but sends the Binding request from an existing
// socket `socket_fd` (which it does not own) and reads the response from it.
// This is required for media: the NAT mapping is per-socket, so STUN must run
// on the very socket RTP/RTCP will use, not on a throwaway one.
std::optional<Endpoint> query_reflexive_address_from(
    int socket_fd, const std::string& host, const std::string& port,
    std::chrono::milliseconds timeout = std::chrono::seconds(5));

}  // namespace stun::client
