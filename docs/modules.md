# Module guide

What each module does and how it works. Designs and open requirements are in
`modules/sip/SPEC.md` and `modules/turn/SPEC.md`.

## Overview

| Module | Path | Builds | Purpose |
|---|---|---|---|
| logging | `logging/` | `stun_log` | Leveled JSON/syslog logging |
| framework | `modules/framework/` | `framework` | Event loop, sockets, TLS, crypto, config |
| STUN core | `modules/stun/core/` | `stun_core` | STUN message format |
| STUN client | `modules/stun/client/` | `stun-client` | "What is my public address?" |
| STUN server | `modules/stun/server/` | `stun-server` | Answers that question |
| TURN core | `modules/turn/core/` | `turn_core` | TURN codecs and allocation state |
| TURN server | `modules/turn/server/` | `turn-server` | Relays traffic for clients behind NAT |
| SIP client | `modules/sip/client/` | `sip-client` | Registration and calls |
| SIP SDP | `modules/sip/sdp/` | `sip_sdp` | Media description in INVITE / 200 OK |
| SIP media | `modules/sip/media/` | `sip_media`, `sip_media_worker` | RTP/RTCP |
| SIP audio | `modules/sip/audio/` | `sip_audio` | G.711, WAV, microphone/speaker |

Dependencies point downwards: executables use their module's libraries, which
use the cores, which use `framework` and `logging`. The cores hold no sockets,
so they can be tested without a network.

External libraries: libevent, OpenSSL, Lua 5.4, Sofia-SIP, oRTP (with
bctoolbox), and the vendored `miniaudio` header.

## logging

- Severity levels follow syslog (`Emergency` … `Debug`); default `Notice`.
- Backends: single-line JSON on stderr (default) or `syslog(3)`.
- Each record has a *module* name (`sip`, `rtp`, `audio`, `client`, `turn`, …),
  and each module can have its own threshold.
- Environment: `STUN_LOG_BACKEND`, `STUN_LOG_LEVEL`. The SIP client also reads
  `log_level = { sip = "debug", rtp = "debug" }` from its config.
- Code logs through `STUN_LOG_*`, `TURN_LOG_*` or `SIP_LOG_*`.

### Call flow: logging

```text
SIP_LOG_NOTICE("sip", fmt, ...)            (macro: STUN_/TURN_/SIP_LOG_*)
  └─ logging::log(level, module, fmt, ...)
       ├─ enabled()            below the module's threshold? return
       ├─ format_v()           printf-style formatting
       └─ write()              takes the mutex
            ├─ emit_syslog()   if Backend::Syslog  → syslog(3)
            └─ emit_stderr()   if Backend::Stderr
                 └─ to_json() → now_utc(), json_escape() → one line on stderr

Startup:  main() → init_from_env() → init(), set_default_level()
          sip-client: set_level(module, parse_level(...)) per log_level entry
```

## framework

Wraps the operating system and third-party C APIs. It knows nothing about STUN
or SIP.

| Part | What it does | How |
|---|---|---|
| `EventLoop` | Read events and periodic timers | libevent; worker threads run it without signal handlers |
| `UdpSocket` | Datagram socket | RAII; `borrow(fd)` uses a socket another library owns |
| `TcpConnection`, `TcpListener` | Buffered streams | libevent `bufferevent` / `evconnlistener` |
| `TlsContext` | Server-side TLS | Loads PEM files, else makes a self-signed certificate |
| crypto | MD5, HMAC-SHA1, random, hex | OpenSSL |
| `LuaConfig` | Reads config files | The file returns a table; a missing file gives an empty config |
| byte order | Big-endian read/write | Used by the STUN and TURN codecs |

### Call flow: framework

```text
EventLoop
  add_read(fd, cb) ──┐
  add_timer(ms, cb) ─┤  register libevent events
                     ▼
  run() / run_for(t) → event_base_dispatch()
                         ├─ fd readable → read_trampoline()  → cb(fd)
                         └─ timer due   → timer_trampoline() → cb()
  stop() → event_base_loopbreak()      remove_read() / remove_timer()

TCP / TLS
  TcpListener(base, port) → accept_trampoline() → accept callback(fd, addr)
      └─ TcpConnection(base, fd)  or  TcpConnection(base, TlsContext::ctx(), fd)
            ├─ set_callbacks(read, event)
            ├─ data   → read_trampoline()  → read callback(conn, bytes)
            ├─ EOF/err → event_trampoline() → event callback(conn, events)
            └─ write() → bufferevent_write()
  TlsContext(cert, key) → load_certificate()  or  generate_self_signed()

Config
  LuaConfig::load_file(path) / load_source(name, text)
      └─ parse()  walks the returned table
  string() / integer() / boolean() / string_table()  read the result
```

## STUN

STUN lets a host behind NAT learn the public `IP:port` a server sees.

**Core** (`stun.h`, `net.h`, `stream_framing.h`)
- Encodes and decodes the 20-byte header and its attributes, padded to 4 bytes.
- `MAPPED-ADDRESS` / `XOR-MAPPED-ADDRESS` (IPv4 and IPv6), `ERROR-CODE`.
- `MESSAGE-INTEGRITY` with long-term credentials, used by TURN.
- Length-prefixed framing for TCP/TLS, and `sockaddr` conversion.

**Client**
- Sends a Binding request, waits (5 s by default), checks the transaction id and
  returns the mapped address.
- `query_reflexive_address()` uses its own socket (the `stun-client` CLI,
  default server `stun.l.google.com:19302`).
- `query_reflexive_address_from(fd, …)` uses an existing socket. NAT mappings are
  per socket, so the SIP client runs this on its RTP socket.

**Server**
- Listens on UDP (3478 by default) and answers each Binding request with the
  sender's address. No authentication.

**Limit:** the answer is the mapping *towards the STUN server*. A NAT may use a
different port for each destination, so a peer can find that port wrong. See
symmetric RTP below.

### Call flow: STUN

```text
stun-client (own socket)
main() → parse_server()
  └─ query_reflexive_address(host, port)
       ├─ resolve_udp() → connect_socket()      opens a socket (no connect(2))
       └─ query_from_socket()
            ├─ make_binding_request() → random_transaction_id()
            ├─ Message::encode() → UdpSocket::send_to()
            ├─ await_response()      EventLoop add_read() + run_for(timeout)
            └─ parse_binding_response()
                 ├─ Message::decode(), check transaction id and type
                 └─ mapped_address() → decode_mapped_address()

SIP media path (existing RTP socket)
query_reflexive_address_from(rtp_fd, host, port)
  └─ resolve_udp() → UdpSocket::borrow(rtp_fd) → query_from_socket()

stun-server
main() → UdpSocket::bind() → EventLoop::add_read() → run()
  on each datagram:
     receive_from() → Message::decode()           ignore non-Binding
       → endpoint_from_sockaddr(sender)
       → make_binding_response() → encode_xor_mapped_address()
       → Message::encode() → send_to(sender)
```

## TURN

TURN relays traffic through a public server when two hosts cannot reach each
other directly. Messages are STUN messages with extra methods.

**Core** (`turn.h`)
- Codecs for `LIFETIME`, `REQUESTED-TRANSPORT`, `CHANNEL-NUMBER` and the compact
  `ChannelData` frame.
- `Allocation` holds one client's relay state: relayed port, permissions (per
  peer IP), channel bindings and expiry times.

**Server**
- Listens on UDP and TCP (3478) and TLS (5349).
- Every request must carry long-term credentials: an unauthenticated request
  gets `401` with a nonce, an expired nonce `438`.
- `Allocate` opens a relay socket (UDP, or a TCP listener) for the client.
- `CreatePermission` / `ChannelBind` state which peers may use it.
- Client to peer: `Send` indication or `ChannelData`. Peer to client: `Data`
  indication or `ChannelData`. Traffic without a permission is dropped.
- A 1-second timer removes expired allocations.
- Config: `turn.lua`. Change the default `user` / `secret` before exposing it.
- IPv4 only. The SIP client does not use TURN yet.

### Call flow: TURN

```text
turn-server: main() → LuaConfig → TurnServer(config) → run() → run_for(0)
  run_for(): bind UDP, TcpListener (3478), TLS listener (5349),
             add_read(client socket), add_timer(1 s → expire_allocations())

Input
  UDP  → handle_client_readable() ─┐
  TCP  → accept_client() → on_tcp_read() → StreamParser::feed() ─┐
                                   ▼                             │
                           handle_datagram()                     │
                             ├─ ChannelData → handle_channel_data()
                             └─ STUN → Message::decode()         │
                                        └─ handle_stun() ◄───────┘

handle_stun()
  Send indication → handle_send_indication() → permitted()? → send to peer
  Request → authenticate()
               ├─ no credentials → make_unauthorized_response()  401 + nonce
               ├─ bad nonce      → make_stale_nonce_response()   438
               ├─ bad integrity  → error 441
               └─ ok, by method:
                    handle_allocate()          create_relay_socket() or TcpListener
                    handle_refresh()           new lifetime; 0 → remove_allocation()
                    handle_create_permission() Allocation::add_permission()
                    handle_channel_bind()      Allocation::bind_channel()
          replies → send_response() → add_message_integrity()

Peer → client
  UDP relay:  handle_peer_data() → permitted()?
                ├─ active_channel_for_peer() → send_channel_data()
                └─ else make_data_indication() → send_response()
  TCP relay:  on_relay_accept() → on_peer_tcp_read() → make_data_indication()
```

## SIP

The SIP client is a user agent: it registers with a server (Kamailio) and makes
or answers calls. Sofia-SIP does signalling and oRTP does media. They never talk
to each other; SDP is the only contract between them.

### client (`sip_client.h`, `local_addr.h`, `main.cpp`)

Actions (`-a`):

| Action | What happens |
|---|---|
| `register` | One REGISTER, then exit |
| `serve` (default) | Register, refresh periodically, auto-answer calls until killed |
| `call` | INVITE with SDP, hold `call_duration_ms`, BYE. Does not register |
| `answer` | Wait for one call and run it until BYE |
| `message` | Send a text MESSAGE |

How it works:
- Sofia-SIP's `nua` API delivers events to one callback on the thread that owns
  the client. Blocking calls run the loop until the awaited event arrives.
- The local bind address comes from `local_url`, else `local_interface`, else the
  address the kernel routes to the registrar.
- **Digest auth:** a `401`/`407` is answered with `username` / `password`; one
  retry, plus another for a stale nonce. INVITE and MESSAGE carry the configured
  `From`.
- **Media address:** with `stun_enabled`, STUN runs on the RTP socket and the
  result goes into SDP; otherwise `media_addr` is used.
- The client does not rewrite its `Contact`; the server handles signalling NAT.

Main config keys: `from`, `registrar`, `username`, `password`, `local_url`,
`stun_enabled`, `stun_server`, `rtp_port_min`, `rtp_port_max`,
`call_duration_ms`, `audio_device`, `log_level`, `log_hex`.

SIP debug logging reads Sofia's transport dump (`TPTAG_DUMP`) from a private
temporary file, so `SIP OUT` / `SIP IN` records are what went on the wire,
including authenticated requests. Digest responses are masked; `log_hex = true`
adds the unmasked bytes for replay. The file grows with every message until the client
exits. Sofia's dump omits the body of messages we **send** (marked in the
record, and missing from its hex), so our SDP is logged on the `SIP OUT INVITE`
and `SIP OUT 200 OK to INVITE` lines. Received messages are complete.

### Call flow: SIP client

```text
main() → LuaConfig → SipClient(config) → run() | serve() | call() | answer() | message()
  SipClient(): local_url, else interface_ipv4() / local_address_for()
               → make_local_url() → nua_create(callback)

register:  run() → send_register() → nua_register() → run_until(nua_r_register)

serve:     serve() → send_register() → su_timer (80% of lifetime → re_register_cb())
                  → su_root_run()    never returns in normal operation

call (caller):
  call(to)
   ├─ MediaWorker::set_audio(), set_port_range(), set_media(0, "", 0)
   ├─ advertise_endpoint() → query_reflexive_address_from(rtp socket)
   ├─ sdp::build_offer()
   ├─ invite() → nua_invite() → run_until(nua_r_invite)
   ├─ sdp::parse_answer() → set_remote() → start()
   ├─ wait_for(incoming_bye, call_duration)      hold the call
   ├─ stop()
   └─ bye() → nua_bye() → run_until(nua_r_bye)   skipped if peer hung up

Events (all arrive in callback())
  401 / 407        → answer_challenge() → nua_authenticate()
  nua_i_invite     → serve: answer_incoming_call()
                       sdp::parse_answer() → MediaWorker::set_media()
                       → advertise_endpoint() → sdp::build_offer()
                       → nua_respond(200) → start()
                     answer(): breaks the loop; answer() does the same steps
  nua_i_bye        → nua_respond(200) → serve: worker->stop(), reset
  nua_i_message    → nua_respond(200)
  expected reply   → status stored, su_root_break()
  nua_i_error      → logged as "stack error"
  every event      → log_sip_message()
```

### sdp (`sdp.h`)

Builds and parses a minimal description of one PCMU audio stream: the `c=`
address and `m=audio` port. No `a=rtcp`, no other codecs.

### Call flow: SDP

```text
build_offer(addr, port)   → "v=0 … c=IN IP4 addr … m=audio port RTP/AVP 0 …"
        used for both the INVITE offer and the 200 OK answer

parse_answer(sdp, addr&, port&)
        reads the c= line and the m=audio line; false if either is missing
        used on the received offer (callee) and answer (caller)
```

### media (`sip_media.h`, `media_worker.h`)

**`MediaSession`** wraps one oRTP session.
- Binds an even RTP port and RTCP on the next one, from the configured range
  (default 30000–40000).
- Manual mode (no oRTP scheduler thread) with the jitter buffer disabled.
- **Symmetric RTP:** starts by sending to the SDP address, then switches to the
  address packets actually arrive from. At least one side must be reachable at
  its SDP address.

**`MediaWorker`** runs media on its own thread so it cannot stall signalling.
- The signalling thread sends start/stop over a socket pair.
- Every 20 ms: capture → G.711 encode → send one whole 160-sample packet. One
  frame is held in reserve so that capture timing cannot leave a tick empty
  (adds about 20 ms of delay); a second packet goes out only if three or more
  frames are still waiting.
- The `media stopped` line also reports `max_tick_gap_ms` (longest wait between
  send ticks), `late_ticks` (35 ms or more) and `capture_dry` (ticks with no
  full frame to send), to tell a late timer from late capture.
- On each readable RTP socket: every waiting packet is received into the jitter
  buffer. Receive uses oRTP's packet API (`rtp_session_recvm_with_ts`).
- `JitterBuffer` (`jitter_buffer.h`) reorders by sequence number and holds 6
  packets (120 ms) before playing. One slot is played per 20 ms of elapsed time;
  a missing packet plays as silence; if the buffer runs empty it rebuilds the
  delay. The `media stopped` line reports `played`, `jb_lost`, `jb_late`,
  `jb_underruns` and `jb_overflows`.
- On stop it logs `media stopped:` with port, remote, `sent`, `received` and
  duration. The remote shown is the SDP one, not the switched one.

### Call flow: media

```text
Signalling thread                         Media thread
-----------------                         ------------
MediaWorker()                             Impl::run()
  socketpair() + std::thread ───────────►   EventLoop add_read(cmd socket)
set_port_range(), set_audio()
set_media(port, remote)
  └─ MediaSession(port, range)
       bind_pair() → bind_session() → new_session()
  └─ set_remote() → rtp_session_set_remote_addr()
start()  ── kStart ───────────────────►  handle_command() → start_loop()
                                           AudioCapture, AudioPlayback
                                           add_read(rtp socket → on_rtp())
                                           add_timer(20 ms → on_tick())

                          on_tick():  AudioCapture::try_read() into the backlog
                                      → send_frame(): linear_to_ulaw()
                                        → MediaSession::send()
                                      → rtp_session_send_with_ts()
                          on_rtp():   MediaSession::try_receive(), until empty
                                      → rtp_session_recvm_with_ts()
                                        (symmetric RTP switches destination here)
                                      → JitterBuffer::push()
                          play_due():  (each tick) JitterBuffer::pop()
                                      → ulaw_to_linear() → AudioPlayback::try_write()

stop()   ── kStop ────────────────────►  stop_loop() → log "media stopped:"
~MediaWorker() ── kShutdown ──────────►  loop.stop(); thread joined
```

### audio (`g711.h`, `wav.h`, `audio_device.h`)

- G.711 μ-law: 16-bit samples to 8-bit and back.
- WAV read/write, 16-bit mono 8 kHz. Not used by the call path yet.
- Capture and playback through miniaudio. `audio_device = "null"` gives silence
  and discards output, for containers.

### Call flow: audio

```text
G.711   linear_to_ulaw(in, out, n)      16-bit PCM → 8-bit μ-law (send path)
        ulaw_to_linear(in, out, n)      8-bit μ-law → 16-bit PCM (receive path)

Capture   AudioCapture(device) → ma_device_start()
          miniaudio thread: capture_callback() → ring buffer
          media thread:     try_read()         ← ring buffer

Playback  AudioPlayback(device) → ma_device_start()
          media thread:     try_write()        → ring buffer
          miniaudio thread: playback_callback() ← ring buffer (silence if empty)

Test devices (no hardware)
          "tone" microphone    capture_callback() generates 440 Hz
          "wav:<path>" speaker try_write() records; write_wav() on close

WAV       read_wav() / write_wav()      also used by the "wav:" speaker

Config    audio_device sets both; mic_device / speaker_device override it
```

## How one call flows

1. Alice (`serve`) registers; the server challenges and stores her contact.
2. Bob (`call`) binds an RTP port, asks STUN for its public address, and sends
   INVITE with SDP. The server challenges (`407`); Bob retries with credentials.
3. The server forwards the INVITE. Alice binds her port, runs STUN and answers
   `200 OK` with her SDP.
4. Bob sends ACK. Both media workers start.
5. RTP flows directly between the clients, not through Kamailio.
6. Bob sends BYE; Alice stops media and returns to waiting.

## Known gaps

- Packet loss seen over the internet was traced to the client (bunched packets);
  the fix is tested on loopback, not yet on a real call.
- RTCP: the server-side switch to the real source was seen in a capture;
  delivery back to the NATed side is unverified.
- Both clients behind NAT need a relay; the client cannot use TURN yet.
- A client cannot answer a challenge on its own BYE after having registered
  (one retry flag is shared by all requests).
- No TLS or SRTP. With symmetric RTP, anyone who reaches an RTP port can
  redirect the stream.
- Test calls send silence, so audio quality is not verified.

## Build and test

Container only (Podman, else Docker):

```bash
podman build -t sofia:latest .
podman run --rm sofia:latest sh -c 'cd build && ctest --output-on-failure'
```
