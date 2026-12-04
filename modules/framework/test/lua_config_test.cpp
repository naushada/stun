#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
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

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void test_write_table() {
    char dir[] = "/tmp/lua_write_XXXXXX";
    CHECK(::mkdtemp(dir) != nullptr);
    const std::string path = std::string(dir) + "/account.lua";

    // every byte comes back unchanged, and nothing in a value is run as Lua
    std::string all;
    for (int b = 0; b < 256; ++b) all += static_cast<char>(b);
    const std::map<std::string, std::string> values = {
        {"username", "alice"},
        {"password", "p\"w' \\ ]] .. os.exit(7) --\n\r1"},
        {"binary", all},
        {"digits", std::string("\x01" "23\x00" "4", 5)},
        {"empty", ""},
        {"end", "a Lua keyword as a key"},
    };
    CHECK(framework::lua_file::write_table(path, "account", values));
    framework::LuaConfig cfg;
    CHECK(cfg.load_file(path));
    CHECK(cfg.string_table("account") == values);
    CHECK(slurp(path).rfind("return {", 0) == 0);

    // readable by its owner only, also when it replaces an open-to-all file
    struct stat info {};
    CHECK(::stat(path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    ::chmod(path.c_str(), 0644);
    CHECK(framework::lua_file::write_table(path, "account", {{"username", "bob"}}));
    CHECK(::stat(path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    CHECK(cfg.load_file(path));
    CHECK(cfg.string_table("account").at("username") == "bob");

    // a failed write leaves the old file alone and no temporary behind
    CHECK(!framework::lua_file::write_table(std::string(dir) + "/no/such/f.lua", "account", values));
    const std::string sub = std::string(dir) + "/taken";
    CHECK(::mkdir(sub.c_str(), 0700) == 0);
    CHECK(!framework::lua_file::write_table(sub, "account", values));
    int entries = 0;
    if (DIR* d = ::opendir(dir)) {
        while (const dirent* e = ::readdir(d)) entries += e->d_name[0] != '.' ? 1 : 0;
        ::closedir(d);
    }
    CHECK(entries == 2);  // account.lua and taken
    ::unlink(path.c_str());
    ::rmdir(sub.c_str());
    ::rmdir(dir);
}

}  // namespace

int main() {
    test_write_table();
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
