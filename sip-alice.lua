-- SIP client configuration. Every option: docs/configuration.md.
-- Required environment: SIP_SERVER (host:port) and SIP_PASSWORD. The rest are
-- optional (see README, Prerequisites).

local function required(name)
	local value = os.getenv(name)
	assert(value and value ~= "", name .. " is not set")
	return value
end

local function number(name, default)
	return math.tointeger(tonumber(os.getenv(name) or "")) or default
end

local server = required("SIP_SERVER")
local domain = server:match("^[^:]+")
local user = os.getenv("SIP_USER") or "alice"

return {
	from = "sip:" .. user .. "@" .. domain,
	-- The user part becomes the REGISTER To/AoR; Kamailio needs it to save().
	registrar = "sip:" .. user .. "@" .. server,
	username = user,
	-- The caller's name in From, shown on the callee's phone. Optional.
	display_name = os.getenv("SIP_DISPLAY_NAME"),
	-- Never write the password here.
	password = required("SIP_PASSWORD"),

	-- The local bind host is derived automatically: from the named interface
	-- when `local_interface` is set, otherwise from the address the kernel
	-- routes to `registrar`. Set `local_url` explicitly to override both.
	local_url = "sip:0.0.0.0:" .. number("SIP_LOCAL_PORT", 5090) .. ";transport=udp",
	-- local_interface = "eth0",   -- optional: pin a specific interface

	stun_enabled = true,
	stun_server = os.getenv("STUN_SERVER"), -- unset = stun.l.google.com:19302
	rtp_port_min = number("RTP_PORT_MIN", 30000),
	rtp_port_max = number("RTP_PORT_MAX", 40000),

	-- Test defaults: send a 440 Hz tone and record what is heard (needs /rec
	-- mounted). "null" gives silence / discards.
	mic_device = os.getenv("MIC_DEVICE") or "tone",
	speaker_device = os.getenv("SPEAKER_DEVICE") or "wav:/rec/alice.wav",

	-- "debug" on "sip" logs every message on the wire as a single-line JSON
	-- record, digest responses masked; log_hex adds the exact bytes (unmasked).
	log_hex = false,
	log_level = {
		sip = os.getenv("SIP_LOG_LEVEL") or "debug",
		rtp = "debug", -- oRTP internals, bridged into the same JSON log
		-- audio = "debug", -- miniaudio device/backend messages
		-- client = "notice", -- STUN queries
	},
}
