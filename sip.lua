-- Default SIP client configuration (see modules/sip/SPEC.md §7).
return {
    from = "sip:alice@example.com",
    registrar = "sip:example.com",
    local_url = "sip:alice@127.0.0.1:5090",
}
