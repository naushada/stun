# STUN

A minimal [STUN](https://datatracker.ietf.org/doc/html/rfc8489) (Session
Traversal Utilities for NAT) implementation with a client, a server, and an
appliance log-shipping setup.

The client sends a Binding request to a STUN server and reports the public
(reflexive) address the server sees. The server answers Binding requests with
the client's reflexive address in a `XOR-MAPPED-ADDRESS` attribute.

## Features

- Correct 20-byte STUN message header (type, length, magic cookie, 96-bit
  transaction id) with big-endian encoding and 4-byte attribute padding.
- `XOR-MAPPED-ADDRESS` and `MAPPED-ADDRESS` encoding/decoding for IPv4 and IPv6.
- Client (Binding request) and server (Binding response) on the shared
  framework (libevent, OpenSSL, Lua).
- Built-in leveled logging library with syslog semantics (see [Logging](#logging)).
- Appliance log shipping via chrony + syslog-ng (see [Log shipping](#log-shipping-appliance)).

## Prerequisites (new installation)

1. **Podman** (preferred) or Docker, and Git. Compilers and libraries come from
   the image; nothing else is needed on the host.
2. Clone and build: `git clone https://github.com/naushada/stun.git`, then
   `cd stun && podman build -t sofia:latest .`
3. **A SIP account** on your server (for Kamailio see
   [the setup guide](docs/kamailio-contabo-setup.md)).
4. **Server addresses and passwords are not set in the configs.** They come
   from the environment; the SIP client stops without `SIP_SERVER` and
   `SIP_PASSWORD`, and TURN without `TURN_PASSWORD`. Create one env file
   per account, outside the repository, readable only by you:

   ```sh
   mkdir -p ~/.sip && chmod 700 ~/.sip
   (umask 077; read -rp 'SIP server (host:port): ' s; read -rsp 'SIP password: ' p; echo
    printf 'SIP_SERVER=%s\nSIP_PASSWORD=%s\n' "$s" "$p" > ~/.sip/alice.env)
   ```

   Write the value without quotes. Use it with
   `podman run --env-file ~/.sip/alice.env ...`, or for the scripts export it in
   your shell: `set -a; . ~/.sip/alice.env; set +a` (only for a password without
   spaces or shell characters). TURN uses `TURN_PASSWORD` the same way.
5. **Firewall** (public hosts): UDP for the SIP port and `30000-40000` (RTP);
   for TURN, `3478`, `5349` and the relay ports.

Then run `./scripts/launch.sh alice` (uses `~/.sip/alice.env`; builds the image
if it is missing, `--build` rebuilds). Usage:
`./scripts/launch.sh [--build] <alice|bob|sip|turn|stun-server|stun-client> [program args]`;
see [launch.sh](docs/configuration.md#launchsh) for the arguments. All settings:
[configuration reference](docs/configuration.md).

## Documentation

- [Configuration reference](docs/configuration.md): every option, defaults and production setup
- [docs/modules.md](docs/modules.md): what each module does and how.
- [docs/kamailio-contabo-setup.md](docs/kamailio-contabo-setup.md): SIP server setup.
- [server/peerlist/README.md](server/peerlist/README.md): the softphone's peer list service.
- [docs/rpi-verification.md](docs/rpi-verification.md): checks to run on a Raspberry Pi.
- [modules/sip/SPEC.md](modules/sip/SPEC.md), [modules/turn/SPEC.md](modules/turn/SPEC.md): designs.

## Layout

```
stun
├── .github/workflows/    # CI (Linux + macOS build + test)
│   └── build.yml
├── logging/              # leveled logging library (static lib stun_log)
│   ├── inc/  src/  test/
│   └── CMakeLists.txt
├── modules/
│   ├── framework/        # shared utilities: event loop, sockets, TLS, crypto, Lua config
│   │   ├── inc/  src/  test/
│   │   └── CMakeLists.txt
│   ├── stun/
│   │   ├── core/         # message format (encode/decode, XOR-MAPPED-ADDRESS)
│   │   ├── client/       # Binding request + CLI
│   │   └── server/       # Binding response + CLI
│   ├── turn/
│   │   ├── SPEC.md
│   │   ├── core/         # TURN message codecs + allocation state
│   │   └── server/       # TURN relay + CLI
│   └── sip/
│       ├── SPEC.md
│       ├── client/       # Sofia-SIP UA (REGISTER/MESSAGE/call/serve) + CLI
│       ├── sdp/          # SDP offer/answer helpers
│       ├── media/        # RTP/RTCP via oRTP + MediaWorker active object
│       └── audio/        # G.711 codec + WAV/miniaudio capture-playback
├── thirdparty/           # vendored miniaudio + appliance log shipping
│   ├── miniaudio/        # vendored single-header audio backend
│   ├── chrony/           # accurate time (appliance)
│   ├── syslog-ng/        # log collection/forwarding
│   ├── collect.sh
│   └── README.md
├── docs/                 # deployment guides
│   └── kamailio-contabo-setup.md
├── scripts/
│   ├── build.sh          # podman build
│   ├── run.sh            # podman run (client|server|turn|sip)
│   └── kamailio-deploy.sh # install Kamailio registrar on a VPS
├── sip.lua               # default SIP client config
├── turn.lua              # default TURN server config
├── Dockerfile
└── CMakeLists.txt
```

## Logging

`logging/` builds a static library (`stun_log`) used by the client and server.

- **Levels** mirror syslog severities: `Emergency`, `Alert`, `Critical`, `Error`,
  `Warning`, `Notice`, `Info`, `Debug`. The default threshold is `Notice`.
- **Per-module thresholds**: `logging::set_level("client", logging::Level::Debug)`.
- **Two backends**:
  - `Stderr` — single-line JSON (default), ideal for containers.
  - `Syslog` — traditional `syslog(3)`, captured by syslog-ng on the appliance.
- The app selects its backend from `STUN_LOG_BACKEND` (`stderr` default, or
  `syslog` / `all`) via `logging::init_from_env()`.

```cpp
logging::init(logging::Backend::Stderr);   // or init_from_env()
logging::set_level("server", logging::Level::Debug);
STUN_LOG_NOTICE("client", "querying %s", host);
```

## Log shipping (appliance)

`thirdparty/collect.sh` runs `chronyd` (accurate time) and `syslog-ng` (log
collection/forwarding), then the STUN app. syslog-ng pushes to a remote endpoint
only when `LOG_REMOTE_HOST` is set; otherwise it keeps logs local.

```bash
# Local only ("does nothing" remote):
./thirdparty/collect.sh

# Forward to a remote syslog server:
LOG_REMOTE_HOST=logs.example.com LOG_REMOTE_PORT=6514 ./thirdparty/collect.sh

# Run the server instead of the client:
STUN_APP=server ./thirdparty/collect.sh
```

See [thirdparty/README.md](thirdparty/README.md) for the full set of variables
and how to point it at Elasticsearch/cloud instead of a syslog endpoint.

## Building (Podman only)

```bash
./scripts/build.sh
```

Or manually:

```bash
podman build -f Dockerfile -t stun:latest .
```

## Running

`run.sh` runs one of the binaries inside the container. The first argument picks
the mode (default `client`):

| Mode | Command |
|------|---------|
| STUN client | `./scripts/run.sh client [stun-server]` |
| STUN server | `./scripts/run.sh server` |
| TURN relay | `./scripts/run.sh turn [port relay-addr]` |
| SIP client | `./scripts/run.sh sip [sip-client args...]` |

### STUN client / server

```bash
# Query a STUN server (default: stun.l.google.com:19302). This is the STUN
# client's whole job: it prints the public (reflexive) host:port the server sees.
./scripts/run.sh client
./scripts/run.sh client stun.l.google.com:19302

# Run the local STUN server on udp/3478
./scripts/run.sh server
```

### SIP client

The SIP client reads its config from a Lua file (`sip.lua` is the default).
`run.sh sip` bind-mounts the repo's `sip.lua` into the container read-only, so you
can edit `registrar`/`from` live without rebuilding the image. It connects to the
`registrar` set there — e.g. a Kamailio server (see
[docs/kamailio-contabo-setup.md](docs/kamailio-contabo-setup.md)):

```bash
# One-shot REGISTER to the registrar in sip.lua (2xx on success)
./scripts/run.sh sip -c sip.lua -a register

# REGISTER, then run the auto-answer loop (incoming calls answered with media)
./scripts/run.sh sip -c sip.lua -a serve

# Send a text MESSAGE
./scripts/run.sh sip -c sip.lua -a message -t sip:bob@example.com -b "hello"

# Place a call (INVITE/ACK/BYE with media)
./scripts/run.sh sip -c sip.lua -a call -t sip:bob@example.com

# Stay registered and type commands: CALL sip:bob@host:5080, HANGUP, QUIT
./scripts/launch.sh alice -a control
```

Control mode is what the softphone uses; its commands and events are described in
[softphone/SPEC.md](softphone/SPEC.md).

See [modules/sip/SPEC.md](modules/sip/SPEC.md) for the full config and action set.

## TURN relay

A minimal [TURN](https://datatracker.ietf.org/doc/html/rfc8656) (Traversal
Using Relays around NAT) server is provided under `modules/turn/`. It builds on
the shared STUN message format and, per allocation, relays UDP application data
between a client and permitted peers.

Supported: `Allocate`, `Refresh`, `CreatePermission`, `ChannelBind`, `Send`
indications, `Data` indications, and `ChannelData`. See
[modules/turn/SPEC.md](modules/turn/SPEC.md) for the design and the current
deferrals (requests use long-term credentials; IPv4 only).

The relay address and ports live in `turn.lua` (mounted read-only by
`run.sh turn`). The container uses host networking: each allocation binds an
ephemeral relay port that a static `-p` mapping cannot publish.

```bash
# Run the TURN relay with turn.lua
./scripts/run.sh turn

# Use an alternate Lua config
./scripts/run.sh turn my-turn.lua
```

## Building and testing natively (CMake, as used by CI)

The supported local workflow is the container build above; these commands are
what CI runs on its Linux/macOS runners.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build
```

Targets: `stun-client`, `stun-server`, `turn-server`, `sip-client`, and the
`*-test` binaries registered with ctest (`stun-log-test`, `framework-crypto-test`,
`framework-tcp-test`, `framework-lua-config-test`, `stun-core-test`,
`stun-client-test`, `stun-server-test`, `turn-core-test`, `turn-server-test`,
`sip-client-test`, `sdp-test`, `sip-media-test`, `sip-media-worker-test`,
`audio-test`).

## License

MIT — see [LICENSE](LICENSE).
