// stun_client.h — client-side helpers for the STUN core.

#pragma once

#include "stun.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace stun::client {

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

}  // namespace stun::client
