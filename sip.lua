-- Default SIP client configuration (see modules/sip/SPEC.md §7).
return {
	from = "sip:alice@217.217.253.235",
	-- registrar = "sip:example.com",
	-- The user part becomes the REGISTER To/AoR; Kamailio needs it to save().
	registrar = "sip:alice@217.217.253.235:5080",
	-- The local bind host is derived automatically: from the named interface
	-- when `local_interface` is set, otherwise from the address the kernel
	-- routes to `registrar`. Set `local_url` explicitly to override both.
	local_url = "sip:0.0.0.0:5090;transport=udp",
	-- local_port = 5090,
	-- local_interface = "eth0",   -- optional: pin a specific interface
	-- Add each SIP message's exact bytes as hex to the debug log, for replay
	-- (xxd -r -p). The hex is not masked: it includes the digest response.
	log_hex = false,
	-- Per-module log levels. "debug" on "sip" logs every message on the wire as
	-- a single-line JSON record, with digest responses masked.
	log_level = {
		sip = "debug",
		rtp = "debug", -- oRTP internals, bridged into the same JSON log
		-- audio = "debug", -- miniaudio device/backend messages
		-- client = "notice", -- STUN queries
	},
	stun_enabled = true,
	username = os.getenv("SIP_USER") or "alice",
	-- Never write the password here: set SIP_PASSWORD (see README, Prerequisites).
	password = assert(os.getenv("SIP_PASSWORD"), "SIP_PASSWORD is not set"),
	-- Optional test devices, e.g. MIC_DEVICE=tone SPEAKER_DEVICE=wav:/rec/x.wav
	mic_device = os.getenv("MIC_DEVICE"),
	speaker_device = os.getenv("SPEAKER_DEVICE"),
}
