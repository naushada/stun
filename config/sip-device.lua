-- SIP client configuration for a softphone device (`sip-client -a control`).
-- The server is preset; the user name and password are entered on the device
-- and saved in account_file. Every option: docs/configuration.md.

local function required(name)
    local value = os.getenv(name)
    assert(value and value ~= "", "environment variable " .. name .. " is not set")
    return value
end

local function number(name, default)
    return math.tointeger(tonumber(os.getenv(name) or "")) or default
end

local server = required("SIP_SERVER") -- host:port, e.g. sip.example.com:5060
local domain = server:match("^[^:]+")

return {
    -- Account: the entered user name is put into these two
    from = "sip:" .. domain,
    registrar = "sip:" .. server,
    -- Its directory must exist and be writable by the client only.
    account_file = os.getenv("SIP_ACCOUNT_FILE") or "/var/lib/softphone/account.lua",
    -- The caller's name in From, for an account set by hand (an enrolled device
    -- sends its own name). Optional.
    display_name = os.getenv("SIP_DISPLAY_NAME"),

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

    -- An incoming call: answered at once (no screen to press Accept on), or it rings
    -- until ANSWER or DECLINE, for at most this long.
    auto_answer = os.getenv("SOFTPHONE_AUTOANSWER") == "1",
    ring_timeout_ms = number("RING_TIMEOUT_MS", 30000),

    -- Logging: no per-message SIP dumps in production.
    log_hex = false,
    log_level = {
        -- "debug" logs every message (digest responses masked), to find faults
        sip = os.getenv("SIP_LOG_LEVEL") or "notice",
        rtp = "warning",
        audio = "warning",
        client = "notice", -- STUN queries
    },
}
