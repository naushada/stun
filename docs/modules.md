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
`call_duration_ms`, `audio_device`, `log_level`.

### sdp (`sdp.h`)

Builds and parses a minimal description of one PCMU audio stream: the `c=`
address and `m=audio` port. No `a=rtcp`, no other codecs.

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
- Every 20 ms: capture → G.711 encode → send.
- On each readable RTP socket: receive → decode → play.
- On stop it logs `media stopped:` with port, remote, `sent`, `received` and
  duration. The remote shown is the SDP one, not the switched one.

### audio (`g711.h`, `wav.h`, `audio_device.h`)

- G.711 μ-law: 16-bit samples to 8-bit and back.
- WAV read/write, 16-bit mono 8 kHz. Not used by the call path yet.
- Capture and playback through miniaudio. `audio_device = "null"` gives silence
  and discards output, for containers.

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

- Roughly 5–10% of packets were not counted in a call over the internet; cause
  unknown.
- RTCP behind NAT is unverified.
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
