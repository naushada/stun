# SIP Client — Design Spec

Status: draft (v1 scope). Drives a TDD implementation.

Follows the project guard rails in `modules/turn/SPEC.md` (they are project-wide).

## 1. Goal

Add a minimal **SIP client** on top of **Sofia-SIP** for signalling and
**oRTP** for RTP/RTCP media. v1 registers with a SIP registrar; later phases
wire it to the existing `stun::client` (reflexive address) and `turn` relay
(for symmetric NAT media).

## 2. Non-goals (deferred)

- **SIP server / registrar / proxy** — this is a client (UA) only.
- **Signalling in v1 only** — SDP offer/answer and media are later phases.
- **ICE / full NAT traversal** — later; v1 just learns the reflexive address.
- **TLS (SIPS) / SRTP / Digest auth** — later phases.
- **Presence (SUBSCRIBE/NOTIFY), messaging (MESSAGE)** — out of scope.

## 3. Directory layout

```
modules/sip/
├── SPEC.md                  # this file
├── client/                  # signalling: Sofia-SIP nua wrapper + CLI
│   ├── inc/sip_client.h
│   ├── src/sip_client.cpp   # → lib sip_client (links sofia-sip-ua)
│   ├── src/main.cpp         # → executable sip-client
│   ├── test/sip_client_test.cpp
│   └── CMakeLists.txt
└── media/                   # RTP/RTCP via oRTP (phase 4)
    ├── inc/sip_media.h
    ├── src/sip_media.cpp    # → lib sip_media (links ortp)
    ├── test/sip_media_test.cpp
    └── CMakeLists.txt
```

## 4. Sofia-SIP (signalling)

- Library: `libsofia-sip-ua-dev` (pkg-config `sofia-sip-ua`), headers under
  `sofia-sip/` (`nua/`, `su/`, `sip/`).
- Use the high-level **`nua` (UA) API**, driven by an `su_root` event loop:
  - `su_root_create()` → `nua_create(root, callback, ctx, NUTAG_URL(...), TAG_NULL())`
  - `nua_register(nua, SIPTAG_FROM(from), SIPTAG_TO(to), SIPTAG_CONTACT(c), TAG_NULL())`
  - the callback receives `nua_event_t` (e.g. `nua_i_register`) + status.

The `sip_client` lib wraps this in a small, testable C++ API (no raw `nua` in
`main.cpp`), consistent with the thin-main rule.

Transport notes:
- A concrete `NUTAG_URL` binds a non-default local port (avoids `*:5060`).
- `NUTAG_OUTBOUND("no_validate")` disables Sofia-SIP's automatic RFC 5626
  outbound/OPTIONS address validation (a Phase-2 NAT concern).
- The REGISTER response arrives as `nua_r_register` (not `nua_i_register`,
  which is an incoming REGISTER).

## 5. oRTP (media)

- Library: `libortp-dev` (pkg-config `ortp`), header `<ortp/ortp.h>`.
- RTP/RTCP sessions: `ortp_init()` → `rtp_session_new(RTP_SESSION_SENDRECV)` →
  `rtp_session_set_payload_type()` / `rtp_session_set_remote_addr()` →
  `rtp_session_send_with_ts()` / `rtp_session_recv_with_ts()` → `ortp_exit()`.
- The `sip_media` lib wraps this behind a small C++ API (create/send/recv), so
  signalling and media stay decoupled.

## 6. STUN / TURN integration (later phases)

- **STUN (phase 2)** — call
  `stun::client::query_reflexive_address(stun_host, stun_port)` to learn the
  public (reflexive) address, and place it in the SIP `Contact`/`Via`.

```cpp
auto reflexive = stun::client::query_reflexive_address("stun.example.com", "3478");
if (reflexive) sip::client::set_contact(*reflexive);
```

- **TURN (phase 4)** — for symmetric NAT, the RTP/RTCP stream from `sip_media`
  is relayed through a TURN allocation (requires a future `turn` client).

## 7. Configuration

Lua config (like `turn.lua`), e.g. `sip.lua`:

```lua
return {
    registrar = "sip:example.com",        -- or "sip:user@example.com"
    from = "sip:alice@example.com",
    stun_server = "stun.example.com:3478",  -- phase 2
    turn_server = "turn.example.com:3478",  -- phase 4 (media relay)
}
```

## 8. Phases

1. **SIP client (Sofia-SIP `nua`)** — REGISTER to a registrar. ✓ done
2. **STUN integration** — reflexive address in `Contact`/`Via`.
3. **Call signalling** — INVITE/ACK/BYE + SDP.
4. **Media (oRTP)** — RTP/RTCP, relayed over TURN for symmetric NAT.

## 9. Testing & build

- Build/test in the container; add `libsofia-sip-ua-dev` and `libortp-dev` to the
  `Dockerfile`.
- New `sip-client-test` (and, in phase 4, `sip-media-test`) registered with
  `ctest`; a loopback registrar/peer harness exercises REGISTER and media flow.
