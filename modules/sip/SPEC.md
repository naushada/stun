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
- **Media NAT (ICE / TURN)** — later; signalling NAT is via `rport` (built-in).
- **TLS (SIPS) / SRTP** — later phases. (Digest auth is now in scope, see §4.1.)
- **Presence (SUBSCRIBE/NOTIFY)** — out of scope. (`MESSAGE` is done in phase 3.)

## 3. Directory layout

```
modules/sip/
├── SPEC.md                  # this file
├── client/                  # signalling: Sofia-SIP nua wrapper + CLI
│   ├── inc/sip_client.h
│   ├── src/sip_client.cpp   # → lib sip_client (links sofia-sip-ua, sip_sdp, sip_media)
│   ├── src/main.cpp         # → executable sip-client
│   ├── test/sip_client_test.cpp
│   └── CMakeLists.txt
├── sdp/                     # SDP offer/answer helpers (pure C++)
│   ├── inc/sdp.h
│   ├── src/sdp.cpp          # → lib sip_sdp
│   ├── test/sdp_test.cpp
│   └── CMakeLists.txt
├── media/                   # RTP/RTCP via oRTP (phase 4)
│   ├── inc/sip_media.h
│   ├── src/sip_media.cpp    # → lib sip_media (links ortp)
│   ├── test/sip_media_test.cpp
│   └── CMakeLists.txt
└── audio/                   # G.711 μ-law codec + WAV PCM I/O
    ├── inc/g711.h
    ├── inc/wav.h
    ├── src/g711.cpp         # → lib sip_audio
    ├── src/wav.cpp
    ├── test/audio_test.cpp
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
- `NUTAG_OUTBOUND("no_natify no_options_keepalive no_validate")`: the client
  does not rewrite its own `Contact` (it can carry a private address). The
  registrar handles NAT (`nathelper`: `fix_nated_register()` /
  `fix_nated_contact()`) and sends the OPTIONS keepalives.
- `NUTAG_MEDIA_ENABLE(0)` disables the SDP offer/answer (soa) engine, so SDP is
  hand-built and hand-parsed (see §5.1) rather than driven by Sofia-SIP's media
  subsystem (which we don't use — media is oRTP).
- The REGISTER response arrives as `nua_r_register` (not `nua_i_register`,
  which is an incoming REGISTER).
- **UAS (incoming call):** `nua_i_invite` → `nua_respond(200 OK + SDP answer)`;
  `nua_i_ack` needs no reply; `nua_i_bye` and `nua_i_cancel` → `200 OK`.
- Sofia-SIP binds each `su_root_t` to one thread — a `SipClient` must be
  constructed and driven from the same thread.

## 4.1 Digest authentication (implemented)

The registrar (Kamailio, `auth` + `auth_db`, MySQL `subscriber` table) now uses
digest authentication.

Requirements:

- **Config:** `Config` gains `username` and `password` (§7).
- **Challenge:** on `401` (`WWW-Authenticate`) or `407` (`Proxy-Authenticate`)
  to REGISTER, INVITE, MESSAGE or BYE, call
  `nua_authenticate(nh, NUTAG_AUTH(…))` with
  `Digest:"<realm>":<username>:<password>`, taking `<realm>` from the challenge.
  A challenge is not a final result: `run_until()` keeps waiting.
- **No retry loop:** if the authenticated request is challenged again (and not
  `stale=true`), fail and log the status. Missing credentials fail the same way.
- **Serve mode:** the periodic re-REGISTER must also answer challenges.
- **`From` on out-of-dialog requests:** INVITE and MESSAGE must set
  `SIPTAG_FROM_STR(config.from)`; otherwise `From` is the private contact, which
  a server using `$fd` as realm and checking `From` rejects.
- **`call` action:** it does not REGISTER first, so it must handle a `407`/`401`
  on the INVITE itself.
- **User name:** if the server checks that the digest user matches the `From`
  user (`auth_check("$fd", "subscriber", "1")`), the comparison is
  case-sensitive: `Alice` does not match `sip:alice@…`. Use one spelling in the
  `subscriber` table, `username` and the URI (lower case recommended).
- **Secrets:** never log the password. Do not commit configs holding real
  passwords. The debug SIP log masks the digest `response` in `Authorization`
  and `Proxy-Authorization`; `log_hex = true` adds the unmasked bytes, so treat
  those logs as sensitive.

## 5. oRTP (media)

- Library: `libortp-dev` (pkg-config `ortp`), header `<ortp/ortp.h>`.
- RTP/RTCP sessions: `ortp_init()` → `rtp_session_new(RTP_SESSION_SENDRECV)` →
  `rtp_session_set_payload_type()` / `rtp_session_set_remote_addr()` →
  `rtp_session_send_with_ts()` / `rtp_session_recv_with_ts()` → `ortp_exit()`.
- The `sip_media` lib wraps this behind a small C++ API (create/send/recv), so
  signalling and media stay decoupled.

### oRTP 4.x gotchas (verified against 4.4.0)

- `ortp_init()`/`ortp_exit()` are process-global and reference-counted; the
  wrapper reference-counts them across sessions so the last session to die runs
  `ortp_exit()`.
- **Manual (scheduler-free) mode** is used: `rtp_session_set_scheduling_mode(0)`
  then `rtp_session_set_blocking_mode(0)`. Receive is non-blocking; the wrapper
  adds a bounded poll so `receive()` reads as blocking without a scheduler
  thread.
- **Disable the jitter buffer**: `rtp_session_enable_jitter_buffer(session, 0)`.
  oRTP 4.x enables it by default and holds packets back until the nominal delay
  elapses, which makes a synchronous roundtrip test appear to receive nothing.
- Receive with `rtp_session_recvm_with_ts()` (one packet per call), not
  `rtp_session_recv_with_ts()`: the latter reads by timestamp range and lost 80
  of 100 packets sent in bursts. Pass a fresh monotonic `user_ts` each call and
  drain until it returns nothing.
- `rtp_session_set_local_addr(..., rtcp_port=-1)` binds RTCP to a random port
  (not `rtp+1`); use `rtp_session_get_local_port()` for the RTP port.

## 5.1 SDP (offer/answer)

- `sip_sdp` builds/parses a minimal single-stream PCMU SDP (`m=audio … RTP/AVP 0`
  with `a=rtpmap:0 PCMU/8000`), pure C++ with no external deps.
- `call()` creates a `sip::media::MediaSession` on an ephemeral port, builds the
  offer from its port + `media_addr` (or the STUN-queried reflexive address, see
  §6), attaches it to the INVITE
  (`SIPTAG_CONTENT_TYPE_STR("application/sdp")` + `SIPTAG_PAYLOAD`), then parses
  the 200 OK's `sip_payload` answer (`nua_r_invite`) to call
  `MediaSession::set_remote()`.
- The answer body is read from `sip_t::sip_payload` (`pl_data`/`pl_len`); the
  callback's `sip_t const*` parameter must be named (not `/*sip*/`) to read it.

### Advertised address (required behaviour)

The `c=`/`o=` address and `m=` port must be reachable by the peer. The
`run-log/sip-call.txt` run does **not** meet this: offer and answer both carry
`127.0.0.1`. Causes:

1. `stun_enabled = true` with no `stun_server` skipped STUN silently (fixed:
   `stun_server` defaults to `stun.l.google.com:19302`, as in `stun-client`).
2. Serve mode did not use STUN (fixed: `call()`, `answer()` and serve mode all
   use `advertise_endpoint()`).

Still required (not yet implemented):

- A STUN failure must not fall back to a loopback address without an explicit
  `media_addr`.

Implemented:

- RTP binds an even port and RTCP the next one, from `rtp_port_min` –
  `rtp_port_max` (default 30000–40000; keep inside the server firewall's range).
- Symmetric RTP: media is sent to the address packets actually come from, not
  only the SDP one. STUN cannot predict the port of a NAT that maps each
  destination differently. This needs one side to be reachable; two such NATs
  still need a relay. It also means any host that reaches the port can redirect
  the stream (no SRTP yet).
- Not covered: RTCP behind NAT (no STUN or test for the RTCP socket).

## 5.2 How Sofia-SIP and oRTP communicate

They do not talk to each other directly. SDP is the only contract between the
signalling layer (Sofia-SIP) and the media layer (oRTP); `sip_client` is the glue:

- **Outgoing (offer):** `call()` asks `MediaSession::local_port()` (plus the
  STUN-queried reflexive address) for the local media endpoint, `sip_sdp` turns
  it into an SDP body, and Sofia-SIP sends that body in the INVITE. Sofia never
  touches oRTP's socket.
- **Incoming (answer):** the INVITE `200 OK` carries the peer's SDP; the nua
  callback reads `sip_t::sip_payload`, `sip_sdp` parses the remote endpoint, and
  `MediaSession::set_remote()` points oRTP at it. oRTP never parses SIP.

The only shared state is the SDP string, plus two one-direction calls:
`MediaSession::rtp_socket()` (oRTP → STUN) and `MediaSession::set_remote()`
(SDP → oRTP). Sofia-SIP and oRTP each own their sockets independently.

## 5.3 Audio (capture/playback + codec)

- `sip_audio` provides the **G.711 μ-law (PCMU) codec** (`linear_to_ulaw` /
  `ulaw_to_linear`) matching the `PCMU/8000` payload we advertise in SDP, a
  minimal **16-bit mono 8 kHz WAV** reader/writer, and a **miniaudio**
  capture/playback backend (`AudioCapture`/`AudioPlayback`).
- **miniaudio** (vendored single header under `thirdparty/miniaudio`) picks the
  platform backend at runtime — ALSA/PulseAudio on Linux, CoreAudio on macOS,
  WASAPI on Windows — and `dlopen()`s it, so no audio dev package is needed at
  build time. `"null"` selects miniaudio's null backend (capture = silence,
  playback = discard) for headless tests; any other name uses the default device.
- The WAV reader/writer is the headless stand-in for a **microphone** (read) and
  **speaker** (write) so the full capture→encode→decode→playback path is testable
  in the container. oRTP only transports packets — it neither captures audio nor
  runs the codec.
- The data path is: mic → linear PCM → `linear_to_ulaw` → `MediaSession::send()`
  → RTP → … → `receive()` → `ulaw_to_linear` → linear PCM → speaker.

## 5.4 MediaWorker (active object)

- The media loop runs on its **own thread** (an active object), so a blocked RTP
  receive can never stall Sofia-SIP signalling.
- The signalling thread drives it via `start()`/`stop()`, delivered to the media
  thread over a `socketpair(AF_UNIX, SOCK_DGRAM)` command channel (`Start`/`Stop`/
  `Shutdown`). The media thread watches the RTP socket *and* the command channel
  on one `framework::EventLoop` (libevent), plus a 20 ms timer for the send
  cadence:
  - `add_read(rtp_socket)` → `MediaSession::try_receive()` → decode → playback.
  - `add_read(cmd_socket)` → Start/Stop/Shutdown.
  - `add_timer(20 ms)` → capture → encode → `send()`.
- `MediaSession::try_receive()` is a single non-blocking receive for use from an
  event-loop callback; `EventLoop::remove_timer(handle)` cancels the send timer
  on Stop.
- Audio endpoints are pluggable: `"null"` (silence/discard) for headless tests,
  or a device name for real capture/playback.

## 6. NAT traversal

Two sockets, two NAT mappings:

| Layer      | Socket                 | Reflexive address          | Mechanism |
|------------|------------------------|----------------------------|-----------|
| Signalling | Sofia-SIP SIP socket   | Via `received`/`rport`     | passive (`NUTAG_OUTBOUND("natify use_rport …")`), no STUN |
| Media      | oRTP RTP/RTCP socket   | STUN binding on that socket| explicit `stun::client::query_reflexive_address_from()` |

- **Signalling** — the SIP socket receives responses on the same socket it sent
  from, so the NAT binding already exists; `rport` + keepalive lets the
  registrar echo the mapping back in `Via`. No STUN query is needed for
  signalling.
- **Media** — the RTP socket is a *different* socket with its own mapping, so its
  reflexive address must be discovered by the media layer itself. STUN must run
  on the very RTP socket (`MediaSession::rtp_socket()`), not a throwaway socket,
  because NAT maps per-socket. When `stun_enabled` is true, `call()` queries
  `stun_server` from that socket and advertises the returned `IP:port`; when
  disabled (the default), it advertises `media_addr` and relies on a server-side
  relay (e.g. Kamailio + rtpengine) to rewrite the SDP and hairpin media.
 
- **Both peers behind one NAT** — their reflexive addresses share a public IP,
  so direct media needs NAT hairpinning, which many NATs lack. Use rtpengine.
- **Symmetric NAT** — STUN alone cannot traverse it; media must go through a TURN
  relay or a server-side media relay such as rtpengine (not yet wired client-side;
  needs the `turn` client).

## 7. Configuration

Lua config (like `turn.lua`), e.g. `sip.lua`:

```lua
return {
    registrar = "sip:example.com",        -- or "sip:user@example.com"
    from = "sip:alice@example.com",
    -- local_url = "sip:alice@192.0.2.1:5090", -- explicit local bind (overrides below)
    local_interface = "",                  -- optional: bind this interface's IPv4 address
    local_port = 5090,                     -- local bind port when the host is derived
    media_addr = "127.0.0.1",              -- SDP c= advertised for local media
    audio_device = "null",                 -- "null" = silence/discard; else a device
    rtp_port_min = 30000,                  -- RTP/RTCP port range
    rtp_port_max = 40000,
    call_duration_ms = 10000,              -- "call": hold time before BYE
    register_refresh_ms = 3600000,         -- re-REGISTER interval (milliseconds)
    stun_enabled = false,                  -- true = query the media reflexive address
    stun_server = "stun.example.com:3478", -- default: stun.l.google.com:19302
    username = "alice",                    -- digest auth user (§4.1)
    password = "<secret>",                 -- digest auth password (§4.1)
    turn_server = "turn.example.com:3478", -- phase 4 (symmetric-NAT relay)
}
```

`local_url` is optional: when empty, the local bind host is derived at startup —
from `local_interface` (an interface name resolved via `getifaddrs()`) when set,
otherwise from the address the kernel routes to `registrar` (a UDP `connect()` +
`getsockname()`), so DHCP address changes need no per-machine config.
`local_port` sets the bind port in that case.

CLI: `sip-client [-c sip.lua] -a <action> [-t <uri>] [-b <text>]`; `sip.lua` is the
default config and `serve` the default action.

## 8. Phases

1. **SIP client (Sofia-SIP `nua`)** — REGISTER to a registrar. ✓ done
2. **Signalling NAT via `rport`** — Sofia-SIP NATifies `Contact`/`Via`. ✓ done
3. **Call signalling** — INVITE/ACK/BYE + MESSAGE. ✓ done (SDP is media, phase 4)
4. **Media (oRTP)** — RTP/RTCP media session (`sip_media`), SDP offer/answer
   (`sip_sdp`), STUN reflexive address for media, UAS incoming-call handling
   (`answer()`), G.711 codec, WAV + miniaudio capture/playback (`sip_audio`),
   the MediaWorker active object (`sip_media_worker`), and the `serve` mode
   (REGISTER + auto-answer loop + periodic re-REGISTER) are done; TURN relay for
   symmetric NAT remains.
5. **Digest auth** (§4.1) — ✓ done
6. **Reachable SDP and oRTP endpoint verification** (§5.1, §10) — to do.

## 9. Testing & build

- Build/test in the container; add `libsofia-sip-ua-dev` and `libortp-dev` to the
  `Dockerfile`.
- New `sip-client-test` (and, in phase 4, `sip-media-test`) registered with
  `ctest`; a loopback registrar/peer harness exercises REGISTER and media flow.

## 10. Verifying the oRTP endpoint

A `200 OK` and `media negotiated` prove signalling only. With a loopback SDP and
both containers on one host network, RTP can flow over `127.0.0.1` and look
healthy although no remote peer could be reached.

Implemented:

- `call` holds the call for `call_duration_ms` (default 10 s) before BYE, or
  until the peer hangs up.
- When media stops, `MediaWorker` logs `media stopped:` with the local RTP port,
  remote endpoint, `sent`, `received` and `duration_ms`. The advertised endpoint
  is in the `media negotiated` / `answered incoming call` records.

Still needed:

- A non-silent source (test tone or WAV) so received audio can be checked.

Pass criteria, for caller and callee:

1. Neither SDP contains a loopback or private address.
2. Sent and received counts are each about 50 per second of call.
3. A capture on the server or peer interface shows RTP (payload type 0) in both
   directions on the negotiated ports.
4. The test is repeated with the two clients on different networks.
