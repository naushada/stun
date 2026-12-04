-- Production TURN server configuration. Every option: docs/configuration.md.
-- Secrets and per-host values come from environment variables.

local function required(name)
    local value = os.getenv(name)
    assert(value and value ~= "", "environment variable " .. name .. " is not set")
    return value
end

return {
    realm = required("TURN_REALM"),
    username = required("TURN_USER"),
    password = required("TURN_PASSWORD"),
    relay_address = required("TURN_RELAY_ADDRESS"), -- the server's public IP
    port = 3478,
    tls_port = 5349, -- 0 disables TLS
    tls_cert = os.getenv("TURN_TLS_CERT") or "", -- "" = self-signed
    tls_key = os.getenv("TURN_TLS_KEY") or "",
}
