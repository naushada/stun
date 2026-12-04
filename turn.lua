-- Default TURN server configuration (see modules/turn/SPEC.md §7).
return {
    realm = os.getenv("TURN_REALM") or "stun",
    username = os.getenv("TURN_USER") or "user",
    -- Never write the password here: set TURN_PASSWORD.
    password = assert(os.getenv("TURN_PASSWORD"), "TURN_PASSWORD is not set"),
    relay_address = os.getenv("TURN_RELAY_ADDRESS") or "127.0.0.1",
    port = 3478,
    tls_port = 5349,   -- 0 disables TLS
    tls_cert = "",     -- PEM path ("" = self-signed)
    tls_key = "",      -- PEM path ("" = self-signed)
}
