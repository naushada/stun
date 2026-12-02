// local_addr.h — determine a local IPv4 address without hardcoding an
// interface IP. Used to seed the SIP client's local bind URL when the config
// does not pin one explicitly.

#pragma once

#include <optional>
#include <string>

namespace sip::client {

// First IPv4 address of the named interface (getifaddrs), or std::nullopt if
// the interface is absent or has no IPv4 address.
std::optional<std::string> interface_ipv4(const std::string& name);

// Local IPv4 address the kernel would use to reach `host:port`, discovered by
// connecting a UDP socket (which sends no packets) and reading getsockname().
// Survives DHCP and multi-homing without needing an interface name.
std::optional<std::string> local_address_for(const std::string& host,
                                             const std::string& port);

}  // namespace sip::client
