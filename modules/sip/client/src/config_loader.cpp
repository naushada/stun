#include "config_loader.h"

#include "log.h"
#include "lua_config.h"

#include <chrono>

namespace sip::client {
namespace {

std::optional<Config> from_lua(framework::LuaConfig& cfg) {
    Config config;
    config.from = cfg.string("from").value_or("");
    config.registrar = cfg.string("registrar").value_or("");
    config.contact = cfg.string("contact").value_or("");
    config.username = cfg.string("username").value_or("");
    config.password = cfg.string("password").value_or("");
    config.local_url = cfg.string("local_url").value_or("");
    config.local_interface = cfg.string("local_interface").value_or("");
    config.local_port = static_cast<int>(cfg.integer("local_port").value_or(5090));
    config.media_addr = cfg.string("media_addr").value_or("127.0.0.1");
    config.stun_server = cfg.string("stun_server").value_or("stun.l.google.com:19302");
    config.stun_enabled = cfg.boolean("stun_enabled").value_or(false);
    config.audio_device = cfg.string("audio_device").value_or("null");
    config.mic_device = cfg.string("mic_device").value_or("");
    config.speaker_device = cfg.string("speaker_device").value_or("");
    config.call_duration =
        std::chrono::milliseconds(cfg.integer("call_duration_ms").value_or(10000));
    config.rtp_port_min = static_cast<int>(cfg.integer("rtp_port_min").value_or(30000));
    config.rtp_port_max = static_cast<int>(cfg.integer("rtp_port_max").value_or(40000));
    config.register_refresh_ms =
        static_cast<int>(cfg.integer("register_refresh_ms").value_or(3600000));

    config.register_retry_ms =
        static_cast<int>(cfg.integer("register_retry_ms").value_or(5000));
    config.register_retry_max_ms =
        static_cast<int>(cfg.integer("register_retry_max_ms").value_or(300000));
    config.media_timeout =
        std::chrono::milliseconds(cfg.integer("media_timeout_ms").value_or(30000));
    config.ring_timeout =
        std::chrono::milliseconds(cfg.integer("ring_timeout_ms").value_or(30000));
    config.auto_answer = cfg.boolean("auto_answer").value_or(false);

    config.account_file = cfg.string("account_file").value_or("");
    config.display_name = cfg.string("display_name").value_or("");
    config.resolv_conf = cfg.string("resolv_conf").value_or("");
    config.log_hex = cfg.boolean("log_hex").value_or(false);

    // Per-module log levels, e.g. log_level = { sip = "debug" }. "debug" on
    // module "sip" logs every message on the wire as a JSON record, digest
    // responses masked; log_hex adds the exact bytes (replay with xxd -r -p). Modules left out keep the global level.
    for (const auto& [module, level] : cfg.string_table("log_level"))
        logging::set_level(module, logging::parse_level(level));

    if (config.from.empty() || config.registrar.empty()) {
        SIP_LOG_ERROR("sip", "config requires 'from' and 'registrar'");
        return std::nullopt;
    }
    return config;
}

}  // namespace

std::optional<Config> load_config_file(const std::string& path) {
    framework::LuaConfig cfg;
    if (!cfg.load_file(path)) {
        SIP_LOG_ERROR("sip", "config error: %s", cfg.error().c_str());
        return std::nullopt;
    }
    return from_lua(cfg);
}

std::optional<Config> load_config_source(const std::string& name, const std::string& text) {
    framework::LuaConfig cfg;
    if (!cfg.load_source(name, text)) {
        SIP_LOG_ERROR("sip", "config error: %s", cfg.error().c_str());
        return std::nullopt;
    }
    return from_lua(cfg);
}

}  // namespace sip::client
