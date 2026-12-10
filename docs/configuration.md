# Configuration reference

All settings the programs read, with their defaults. Config files are Lua files
that return a table. Because they are Lua, they can read environment variables
with `os.getenv`, which the production files in [`config/`](../config) do.

**Types matter:** a value of the wrong type is ignored and the default is used.
Write numbers as `5090`, not `"5090"`, and booleans as `true`, not `"true"`.
Unknown keys are ignored without a warning, so check spelling.

New installation? Start with
[Prerequisites](../README.md#prerequisites-new-installation).

| Config file | Variables it reads |
|---|---|
| `sip.lua`, `sip-alice.lua`, `sip-bob.lua` | **required:** `SIP_SERVER` (`host:port`), `SIP_PASSWORD`. Optional: `SIP_USER`, `SIP_DISPLAY_NAME` (the caller's name in `From`), `SIP_LOCAL_PORT`, `SIP_LOG_LEVEL`, `STUN_SERVER`, `RTP_PORT_MIN`, `RTP_PORT_MAX`, `MIC_DEVICE` (default `tone`), `SPEAKER_DEVICE` (default `wav:/rec/<alice, bob or sip>.wav`) |
| `turn.lua` | **required:** `TURN_PASSWORD`. Optional: `TURN_USER`, `TURN_REALM`, `TURN_RELAY_ADDRESS` |
| `config/*.lua` | see [Production deployment](#production-deployment) |

Environment variables are visible to anyone with root on the host (for example
through `podman inspect`): this keeps secrets out of Git, it is not a secret
store.

## launch.sh

Builds the image if it is missing and runs one program in it.

```text
./scripts/launch.sh [--build] <target> [program arguments...]
```

The order matters: `--build` comes before the target, and everything after the
target is passed to the program.

| Argument | Needed | Meaning |
|---|---|---|
| `--build` | after `git pull` or a code change | Rebuild even if the image exists |
| `<target>` | always | See below |
| program arguments | depends on the target | As in [Command lines](#command-lines) |

| Target | Program and config | Settings from | Program arguments |
|---|---|---|---|
| `alice` | `sip-client`, `sip-alice.lua` | `~/.sip/alice.env`, shell | `-a`, `-t`, `-b`; none = `serve` |
| `bob` | `sip-client`, `sip-bob.lua` | `~/.sip/bob.env`, shell | same |
| `sip` | `sip-client`, `sip.lua` | `~/.sip/sip.env`, shell | same |
| `turn` | `turn-server`, `turn.lua` | `~/.sip/turn.env`, shell | none |
| `stun-server` | `stun-server` | shell | `[port]`; only `3478` is published |
| `stun-client` | `stun-client` | shell | `[host[:port]]` |

A variable set in the shell overrides the env file.

| Script variable | Default | Meaning |
|---|---|---|
| `ENGINE` | `podman`, else `docker` | Container engine |
| `IMAGE` | `sofia:latest` | Image name |
| `SIP_ENV_DIR` | `~/.sip` | Where the env files are |
| `REC_DIR` | `<repo>/run-log` | Mounted at `/rec` for recordings (SIP targets) |

Examples (replace `host:port` with your server):

```sh
./scripts/launch.sh --help
./scripts/launch.sh --build bob -a register                  # check the login
./scripts/launch.sh alice                                    # wait for calls
./scripts/launch.sh bob -a call -t sip:alice@host:port       # call
./scripts/launch.sh bob -a message -t sip:alice@host:port -b "hello"
MIC_DEVICE=tone ./scripts/launch.sh bob -a call -t sip:alice@host:port
SPEAKER_DEVICE=wav:/rec/alice.wav ./scripts/launch.sh alice  # record
SIP_LOG_LEVEL=notice ./scripts/launch.sh alice               # quieter log
./scripts/launch.sh turn
./scripts/launch.sh stun-client stun.l.google.com:19302
```

The program runs in the foreground; stop it with Ctrl-C. To keep a log:
`./scripts/launch.sh alice 2>&1 | tee alice.log`.

## Installing without a container

After building (as in the `Dockerfile`):

```sh
cmake --install build --prefix /usr/local   # DESTDIR=... for packaging
```

| Installed | Path under the prefix |
|---|---|
| `sip-client`, `stun-client`, `stun-server`, `turn-server` | `bin/` |
| `sip-prod.lua`, `sip-device.lua`, `turn-prod.lua` | `share/stun/config/` |

The installed `sip-client` looks for `sip.lua` in the current directory: pass
`-c <path>` for any other config.

## Command lines

| Program | Usage |
|---|---|
| `sip-client` | `-c <file>` config (default `sip.lua`, `-` = stdin); `-a register\|message\|call\|answer\|serve` (default `serve`); `-t <uri>` destination for call/message; `-b <text>` message body; `-h` help |
| `turn-server` | `[file]` config (default `turn.lua`; `-` or piped input = stdin) |
| `stun-server` | `[port]` (default `3478`); no config file |
| `stun-client` | `[host[:port]]` (default `stun.l.google.com:19302`) |

## Environment variables (all programs)

| Variable | Values | Default |
|---|---|---|
| `STUN_LOG_BACKEND` | `stderr`, `syslog`, `all` (or `both`) | `stderr` |
| `STUN_LOG_LEVEL` | `debug`, `info`, `notice`, `warning`, `error`, `critical`, `alert`, `emergency` (also `warn`, `crit`, `emerg`) | `notice` |

An unrecognised value falls back to `stderr` / `notice`.

## sip-client

### Account and signalling

| Key | Type | Default | Meaning |
|---|---|---|---|
| `from` | string | **required** | Own address, e.g. `sip:alice@example.com` |
| `registrar` | string | **required** | `sip:user@host:port`; the user part is the account registered |
| `username` | string | `""` | Digest user. Case-sensitive on the server |
| `password` | string | `""` | Digest password. Without both, a `401`/`407` cannot be answered |
| `contact` | string | `""` | Contact sent in REGISTER; empty = Sofia builds it |
| `local_url` | string | `""` | Bind URL, e.g. `sip:0.0.0.0:5090;transport=udp`. If set, the two keys below are ignored |
| `local_interface` | string | `""` | Bind to this interface's IPv4 address; empty = the address that routes to `registrar` |
| `local_port` | number | `5090` | SIP port when `local_url` is empty |
| `register_refresh_ms` | number | `3600000` | `serve`, `control`: requested lifetime (sent in seconds); re-registers at 80% of it |
| `register_retry_ms` | number | `5000` | `control`: first wait after a failed REGISTER, then doubled |
| `register_retry_max_ms` | number | `300000` | `control`: longest wait; used at once after 401, 403 or 407 |
| `display_name` | string | `""` | `call`, `control`: the caller's name in `From` (`"Front desk" <sip:…>`) for an account set by hand; the callee's phone shows it. An enrolled device sends its own name instead. Plain printable characters only, no quote or backslash, at most 32 |
| `account_file` | string | `""` | `control`: Lua file where `ACCOUNT` saves the SIP login (owner-readable only). A saved login replaces `username`, `password` and the user in `from` and `registrar` |
| `resolv_conf` | string | `""` | all: a resolv.conf-style file with the DNS servers (`nameserver 1.2.3.4` lines). Empty uses `/etc/resolv.conf`. Set it where that file does not exist: the iOS app writes one with the phone's DNS servers. |

### Media

| Key | Type | Default | Meaning |
|---|---|---|---|
| `stun_enabled` | boolean | `false` | Ask a STUN server for the public RTP address and put it in SDP |
| `stun_server` | string | `stun.l.google.com:19302` | `host[:port]`, port `3478` if omitted |
| `media_addr` | string | `127.0.0.1` | Address put in SDP when STUN is off or fails. The default only works on one host |
| `rtp_port_min` | number | `30000` | RTP/RTCP range; RTP takes an even port, RTCP the next |
| `rtp_port_max` | number | `40000` | Open this range for UDP in the firewall |
| `call_duration_ms` | number | `10000` | `call`: hang up after this; `0` = wait for the peer to hang up |

### Audio

| Key | Type | Default | Meaning |
|---|---|---|---|
| `audio_device` | string | `null` | Microphone and speaker. `null` = silence / discard; any other value = the platform default device |
| `mic_device` | string | `""` | Overrides the microphone. `tone` = 440 Hz test tone |
| `speaker_device` | string | `""` | Overrides the speaker. `wav:/path.wav` = record to a file (up to 10 minutes, written when the call ends, overwritten by the next) |

A device name other than these does not select that particular device; the
platform default is used.

The sample (test) configs default to the `tone` microphone and a WAV speaker;
`config/sip-prod.lua` defaults to `null` and takes `AUDIO_DEVICE`,
`MIC_DEVICE` and `SPEAKER_DEVICE`.

### Real audio in production

For a real microphone or speaker use any device name other than `null`, `tone`
or `wav:...`, for example `AUDIO_DEVICE=default`:

- The image includes the ALSA library (`libasound2`).
- `launch.sh` passes `/dev/snd` into the container when the host has it. With
  `podman run` yourself, add `--device /dev/snd`.
- The system default device is used; a particular card cannot be chosen yet.
- On success the log shows `microphone opened: backend ALSA, device ...`. If no
  device opens it shows `cannot open microphone` and the call carries on silent.

**Not tried on real hardware.** It needs a Linux host with a sound card: a VPS
has none, and containers on macOS cannot reach the Mac's microphone. There is
no echo cancellation, so use a headset.

### Logging

| Key | Type | Default | Meaning |
|---|---|---|---|
| `log_level` | table | `{}` | Level per module: `sip`, `rtp` (oRTP), `audio`, `client` (STUN queries) |
| `log_hex` | boolean | `false` | With `sip = "debug"`, add each message's bytes as hex. **Not masked** |

`sip = "debug"` logs every message with digest responses masked, and keeps a
temporary file of unmasked messages in `/tmp` that grows until exit. Use it for
troubleshooting, not in normal operation.

### Annotated example: what is needed when

```lua
return {
    -- ALWAYS needed
    from = "sip:alice@example.com",
    registrar = "sip:alice@example.com:5060",

    -- Needed when the server challenges with 401/407 (digest authentication)
    username = "alice",
    password = assert(os.getenv("SIP_PASSWORD"), "SIP_PASSWORD is not set"),

    -- Needed only to fix the local port, e.g. a second client on the same host
    -- (give each its own port) or a firewall rule that expects one
    local_url = "sip:0.0.0.0:5090;transport=udp",
    -- Needed only without local_url, on a host with several interfaces
    -- local_interface = "eth0",
    -- local_port = 5090,
    -- Needed only if the server must see a particular Contact
    -- contact = "sip:alice@203.0.113.5:5090",

    -- Needed with `-a serve` when behind NAT, or when the server limits the
    -- registration lifetime (milliseconds)
    register_refresh_ms = 300000,

    -- Needed when behind NAT (also harmless on a public host)
    stun_enabled = true,
    -- Needed only to use your own STUN server
    -- stun_server = "stun.example.com:3478",
    -- Needed when STUN is off and the peer is on another machine
    -- media_addr = "203.0.113.5",

    -- Needed when the firewall allows a different UDP range
    -- rtp_port_min = 30000,
    -- rtp_port_max = 40000,

    -- Needed with `-a call`: how long to hold it (0 = until the peer hangs up)
    call_duration_ms = 10000,

    -- Needed only to use a real microphone and speaker ("default")
    -- audio_device = "default",
    -- Needed only for testing: send a tone, record what is heard
    -- mic_device = "tone",
    -- speaker_device = "wav:/rec/alice.wav",   -- mount /rec in the container

    -- Needed only when troubleshooting
    -- log_level = { sip = "debug", rtp = "debug" },
    -- Needed only to replay messages byte for byte; exposes digest responses
    -- log_hex = true,
}
```

The `-t <uri>` option is needed with `-a call` and `-a message`, and
`-b <text>` with `-a message`.

## turn-server

| Key | Type | Default | Meaning |
|---|---|---|---|
| `realm` | string | `stun` | Digest realm |
| `username` | string | **required** | The single TURN account |
| `password` | string | **required** | Its password |
| `relay_address` | string | `127.0.0.1` | Address given to clients for relayed traffic: use the public IP |
| `port` | number | `3478` | UDP and TCP listening port |
| `tls_port` | number | `5349` | TLS port; `0` disables TLS |
| `tls_cert` | string | `""` | PEM certificate chain |
| `tls_key` | string | `""` | PEM private key. If either is empty, a self-signed certificate is generated |

The server refuses to start without `username` and `password`, which also
catches a wrong config path. The sample `turn.lua` uses user `user` and reads
`TURN_PASSWORD`; it relays on `127.0.0.1`, for local testing.

Relay ports are chosen by the operating system (not configurable), so the
firewall must allow that range. Lifetimes are fixed: allocation 600 s (client
may ask up to 3600 s), permission 300 s, channel 600 s.

### Annotated example: what is needed when

```lua
return {
    -- ALWAYS needed: the server does not start without these two
    username = "turnuser",
    password = assert(os.getenv("TURN_PASSWORD"), "TURN_PASSWORD is not set"),

    -- Needed for any client on another machine: the server's public IP
    relay_address = "203.0.113.10",
    -- Needed to match what clients expect (usually your domain)
    realm = "example.com",

    -- Needed only to change the listening ports
    -- port = 3478,
    -- tls_port = 5349,   -- 0 if you do not want TLS

    -- Needed when clients verify the certificate (self-signed otherwise)
    -- tls_cert = "/certs/fullchain.pem",
    -- tls_key = "/certs/privkey.pem",
}
```

## Fixed values (not configurable)

| Value | Setting |
|---|---|
| Codec | G.711 μ-law (PCMU), 8 kHz mono |
| Packet size | 20 ms (160 samples) |
| Jitter buffer | 6 packets (120 ms) |
| RTP | symmetric: replies go to where packets come from |

## Production deployment

### SIP client

Keep secrets in a file only you can read, for example `/etc/sip-client.env`:

```sh
SIP_USER=alice
SIP_PASSWORD=change-me
SIP_SERVER=sip.example.com:5060
# optional, with their defaults:
# SIP_LOCAL_PORT=5090
# STUN_SERVER=stun.l.google.com:19302
# RTP_PORT_MIN=30000
# RTP_PORT_MAX=40000
# AUDIO_DEVICE=null
# MIC_DEVICE=          # override one side of AUDIO_DEVICE
# SPEAKER_DEVICE=      # e.g. wav:/rec/call.wav (also mount /rec)
# CALL_DURATION_MS=0
```

Write values without quotes; Podman and Docker pass quotes through as part of
the value.

```sh
sudo chmod 600 /etc/sip-client.env
sudo podman run -d --name sip-client --init --restart=always --network host \
  --env-file /etc/sip-client.env \
  -v "$PWD/config/sip-prod.lua:/app/sip.lua:ro" \
  sofia:latest ./build/sip-client -a serve
sudo podman logs -f sip-client        # expect "registered (200)"
```

A missing required variable stops the client with
`environment variable ... is not set`. After a reboot, containers started with
`--restart=always` need `podman-restart.service` enabled (or a systemd unit).

### TURN server

`/etc/turn-server.env`:

```sh
TURN_REALM=example.com
TURN_USER=turnuser
TURN_PASSWORD=change-me
TURN_RELAY_ADDRESS=203.0.113.10
# TURN_TLS_CERT=/certs/fullchain.pem
# TURN_TLS_KEY=/certs/privkey.pem
```

```sh
sudo podman run -d --name turn-server --init --restart=always --network host \
  --env-file /etc/turn-server.env \
  -v "$PWD/config/turn-prod.lua:/app/turn.lua:ro" \
  sofia:latest ./build/turn-server turn.lua
```

For a real certificate, also mount it: `-v /etc/letsencrypt:/certs:ro` with the
matching paths.

## Before relying on this in production

The configuration cannot fix these:

- **No encryption** of SIP (no TLS) or media (no SRTP).
- **One call at a time:** a second incoming call replaces the first one's media.
- **Real audio devices are untested;** only the null, tone and WAV devices.
- **`serve` mode** cannot answer a challenge to its own BYE after registering.
- **Both ends behind NAT** needs a relay; the SIP client does not use TURN.
- **The container runs as root,** and its image includes the build tools.
- **Clock drift** between sender and sound card is not corrected on long calls.
