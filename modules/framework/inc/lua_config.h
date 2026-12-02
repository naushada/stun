// lua_config.h — a generic Lua config parser (Lua C API). The Lua source
// returns a top-level table; fields are read into a string-keyed variant map.
// No project types.

#pragma once

#include <map>
#include <optional>
#include <string>
#include <variant>

typedef struct lua_State lua_State;  // Lua (global namespace)

namespace framework {

class LuaConfig {
public:
    using Value = std::variant<long long, double, std::string, bool>;
    using StringTable = std::map<std::string, std::string>;

    // Parse a Lua file (it returns a table). A missing file yields an empty
    // config and returns true; a Lua error returns false and sets error().
    bool load_file(const std::string& path);

    // Parse Lua source from a buffer (e.g. stdin).
    bool load_source(const std::string& name, const std::string& source);

    const std::string& error() const { return error_; }
    bool has(const std::string& key) const;
    std::optional<std::string> string(const std::string& key) const;
    std::optional<long long> integer(const std::string& key) const;
    std::optional<bool> boolean(const std::string& key) const;

    // A nested table of string -> string (e.g. log_level = { sip = "debug" });
    // empty when the key is absent or not such a table.
    StringTable string_table(const std::string& key) const;

private:
    bool parse(lua_State* L);

    std::string error_;
    std::map<std::string, Value> values_;
    std::map<std::string, StringTable> tables_;
};

}  // namespace framework
