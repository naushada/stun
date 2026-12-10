// Reads a SipClient configuration from a Lua file (keys: docs/configuration.md).
#pragma once

#include "sip_client.h"

#include <optional>
#include <string>

namespace sip::client {

/// The configuration in the Lua file `path`, or nothing (the reason is logged):
/// unreadable file, bad Lua, or no `from` / `registrar`. Also applies `log_level`.
std::optional<Config> load_config_file(const std::string& path);

/// The same from Lua text already in memory; `name` is used in messages.
std::optional<Config> load_config_source(const std::string& name, const std::string& text);

}  // namespace sip::client
