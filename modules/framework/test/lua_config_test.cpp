#include "lua_config.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_parse() {
    framework::LuaConfig cfg;
    bool ok = cfg.load_source("test", R"lua(
        return {
            realm = "stun",
            username = "user",
            port = 3478,
            tls_port = 5349,
            enabled = true,
        }
    )lua");
    CHECK(ok);
    CHECK(cfg.error().empty());

    CHECK(cfg.string("realm") == std::string("stun"));
    CHECK(cfg.string("username") == std::string("user"));
    CHECK(cfg.integer("port") == 3478);
    CHECK(cfg.integer("tls_port") == 5349);
    CHECK(cfg.boolean("enabled") == true);

    CHECK(!cfg.has("missing"));
    CHECK(cfg.string("missing") == std::nullopt);
    CHECK(cfg.integer("missing") == std::nullopt);
    CHECK(cfg.boolean("missing") == std::nullopt);
}

void test_string_table() {
    framework::LuaConfig cfg;
    bool ok = cfg.load_source("test", R"lua(
        return {
            log_level = { sip = "debug", stun = "notice" },
            scalar = "x",
        }
    )lua");
    CHECK(ok);

    auto levels = cfg.string_table("log_level");
    CHECK(levels.size() == 2);
    CHECK(levels["sip"] == "debug");
    CHECK(levels["stun"] == "notice");

    // A scalar or a missing key is an empty table.
    CHECK(cfg.string_table("scalar").empty());
    CHECK(cfg.string_table("missing").empty());
}

void test_syntax_error() {
    framework::LuaConfig cfg;
    bool ok = cfg.load_source("test", "return { port = ");  // truncated
    CHECK(!ok);
    CHECK(!cfg.error().empty());
}

void test_missing_file_is_nonfatal() {
    framework::LuaConfig cfg;
    bool ok = cfg.load_file("/nonexistent/path/definitely-not-here.lua");
    CHECK(ok);  // non-fatal: empty config
    CHECK(cfg.error().empty());
    CHECK(!cfg.has("anything"));
}

void test_not_a_table() {
    framework::LuaConfig cfg;
    bool ok = cfg.load_source("test", "return 42");
    CHECK(!ok);
    CHECK(!cfg.error().empty());
}

}  // namespace

int main() {
    test_parse();
    test_string_table();
    test_syntax_error();
    test_missing_file_is_nonfatal();
    test_not_a_table();

    if (failures == 0) {
        std::printf("All lua config tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
