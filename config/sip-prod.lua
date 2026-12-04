-- Production SIP client configuration. Every option: docs/configuration.md.
-- Secrets and per-host values come from environment variables, so this file
-- holds no passwords and can be committed.

local function required(name)
    local value = os.getenv(name)
    assert(value and value ~= "", "environment variable " .. name .. " is not set")
    return value
end

local function number(name, default)
    return math.tointeger(tonumber(os.getenv(name) or "")) or default
end

local user = required("SIP_USER")
local server = required("SIP_SERVER") -- host:port, e.g. sip.example.com:5060
local domain = server:match("^[^:]+")

return {
    -- Account
    from = "sip:" .. user .. "@" .. domain,
    registrar = "sip:" .. user .. "@" .. server,
    username = user,
    password = required("SIP_PASSWORD"),

    -- Signalling
    local_url = "sip:0.0.0.0:" .. number("SIP_LOCAL_PORT", 5090) .. ";transport=udp",
    -- Short enough to keep a NAT mapping from going stale for long.
    register_refresh_ms = 300000,

    -- Media
    stun_enabled = true,
    stun_server = os.getenv("STUN_SERVER") or "stun.l.google.com:19302",
    rtp_port_min = number("RTP_PORT_MIN", 30000),
    rtp_port_max = number("RTP_PORT_MAX", 40000),
    audio_device = os.getenv("AUDIO_DEVICE") or "null",
    -- Set only to override one side of audio_device.
    mic_device = os.getenv("MIC_DEVICE"),
    speaker_device = os.getenv("SPEAKER_DEVICE"),
    call_duration_ms = number("CALL_DURATION_MS", 0), -- 0 = until the peer hangs up

    -- Logging: no per-message SIP dumps in production.
    log_hex = false,
    log_level = {
        sip = "notice",
        rtp = "warning",
        audio = "warning",
        client = "notice", -- STUN queries
    },
}
