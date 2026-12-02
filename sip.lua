-- Default SIP client configuration (see modules/sip/SPEC.md §7).
return {
	from = "sip:alice@example.com",
	-- registrar = "sip:example.com",
	registrar = "sip:217.217.253.235",
	-- The local bind host is derived automatically: from the named interface
	-- when `local_interface` is set, otherwise from the address the kernel
	-- routes to `registrar`. Set `local_url` explicitly to override both.
	local_port = 5090,
	-- local_interface = "eth0",   -- optional: pin a specific interface
}
