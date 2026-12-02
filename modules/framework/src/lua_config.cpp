#include "lua_config.h"

// Lua headers are C; wrap them so C++ gets C linkage. (Debian/Ubuntu's
// luaconf.h normally emits extern "C" via LUA_API, but not on every release.)
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <memory>

namespace framework {

namespace {

struct LuaStateDeleter {
    void operator()(lua_State* L) const {
        if (L) lua_close(L);
    }
};
using LuaStatePtr = std::unique_ptr<lua_State, LuaStateDeleter>;

std::optional<LuaConfig::Value> extract_value(lua_State* L, int idx) {
    switch (lua_type(L, idx)) {
    case LUA_TBOOLEAN:
        return LuaConfig::Value(static_cast<bool>(lua_toboolean(L, idx)));
    case LUA_TNUMBER:
        if (lua_isinteger(L, idx))
            return LuaConfig::Value(static_cast<long long>(lua_tointeger(L, idx)));
        return LuaConfig::Value(static_cast<double>(lua_tonumber(L, idx)));
    case LUA_TSTRING: {
        size_t len = 0;
        const char* s = lua_tolstring(L, idx, &len);
        return LuaConfig::Value(std::string(s, len));
    }
    default:
        return std::nullopt;
    }
}

}  // namespace

bool LuaConfig::load_file(const std::string& path) {
    error_.clear();
    values_.clear();
    tables_.clear();

    LuaStatePtr L(luaL_newstate());
    if (!L) {
        error_ = "luaL_newstate failed";
        return false;
    }
    luaL_openlibs(L.get());

    if (luaL_dofile(L.get(), path.c_str()) != LUA_OK) {
        const char* msg = lua_tostring(L.get(), -1);
        if (msg && std::string(msg).find("cannot open") != std::string::npos)
            return true;  // missing file -> empty config (non-fatal)
        error_ = msg ? msg : "unknown lua error";
        return false;
    }
    return parse(L.get());
}

bool LuaConfig::load_source(const std::string& name, const std::string& source) {
    error_.clear();
    values_.clear();
    tables_.clear();

    LuaStatePtr L(luaL_newstate());
    if (!L) {
        error_ = "luaL_newstate failed";
        return false;
    }
    luaL_openlibs(L.get());

    if (luaL_loadbuffer(L.get(), source.data(), source.size(), name.c_str()) != LUA_OK ||
        lua_pcall(L.get(), 0, 1, 0) != LUA_OK) {
        const char* msg = lua_tostring(L.get(), -1);
        error_ = msg ? msg : "unknown lua error";
        return false;
    }
    return parse(L.get());
}

bool LuaConfig::parse(lua_State* L) {
    if (!lua_istable(L, -1)) {
        error_ = "config must return a table";
        return false;
    }

    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            const char* key = lua_tostring(L, -2);
            if (lua_type(L, -1) == LUA_TTABLE) {
                StringTable t;
                lua_pushnil(L);
                while (lua_next(L, -2) != 0) {
                    if (lua_type(L, -2) == LUA_TSTRING &&
                        lua_type(L, -1) == LUA_TSTRING) {
                        const char* v = lua_tostring(L, -1);
                        t[lua_tostring(L, -2)] = v;
                    }
                    lua_pop(L, 1);
                }
                tables_[key] = std::move(t);
            } else if (auto v = extract_value(L, -1)) {
                values_[key] = *v;
            }
        }
        lua_pop(L, 1);  // pop value, keep key for the next iteration
    }
    lua_pop(L, 1);  // pop the table
    return true;
}

bool LuaConfig::has(const std::string& key) const {
    return values_.count(key) != 0;
}

std::optional<std::string> LuaConfig::string(const std::string& key) const {
    auto it = values_.find(key);
    if (it == values_.end()) return std::nullopt;
    if (auto* s = std::get_if<std::string>(&it->second)) return *s;
    return std::nullopt;
}

std::optional<long long> LuaConfig::integer(const std::string& key) const {
    auto it = values_.find(key);
    if (it == values_.end()) return std::nullopt;
    if (auto* n = std::get_if<long long>(&it->second)) return *n;
    if (auto* d = std::get_if<double>(&it->second)) return static_cast<long long>(*d);
    return std::nullopt;
}

std::optional<bool> LuaConfig::boolean(const std::string& key) const {
    auto it = values_.find(key);
    if (it == values_.end()) return std::nullopt;
    if (auto* b = std::get_if<bool>(&it->second)) return *b;
    return std::nullopt;
}

LuaConfig::StringTable LuaConfig::string_table(const std::string& key) const {
    auto it = tables_.find(key);
    return it == tables_.end() ? StringTable{} : it->second;
}

}  // namespace framework
