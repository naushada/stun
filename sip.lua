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
	-- Per-module log levels. "debug" on "sip" logs every exchanged message as
	-- a single-line JSON record (text + hex, replayable with xxd -r -p).
	log_level = {
		sip = "debug",
		rtp = "debug", -- oRTP internals, bridged into the same JSON log
		-- audio = "debug", -- miniaudio device/backend messages
		-- stun = "notice",
	},
	stun_enabled = true,
}
