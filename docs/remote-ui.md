# The softphone screen on one machine, the SIP client on a Pi

Status: **built and partly tested.** The relay, its token check and the path from
the container to it were tried. The whole chain with a real Pi (screen, SIP
registration, call) has **not** been run yet: record the result at the end.
For development only: see "Limits and security".

## Why this works

The softphone is two programs joined by text through two pipes
([softphone/SPEC.md](../softphone/SPEC.md) sections 2 and 4, and the
[launcher](../softphone/launcher/README.md)):

```text
UI (Java) ── commands: CALL, HANGUP, ACCOUNT ... ──▶ SIP client
UI (Java) ◀── events: REGISTERED, RINGING, CONNECTED ... ── SIP client
```

The UI never touches audio or SIP. The client never draws anything. So the
client can run somewhere else, as long as the same lines travel between them.
That lets us test the full user interface before the Pi has Java or a screen,
and use the Pi's real headset and network for the call.

## The pieces

```text
 This machine (Mac)                                         Raspberry Pi
┌────────────────────────────────────────────┐
│ container softphone-try                    │
│   launcher ─┬─ Java UI ── shown in browser │
│             └─ pi-client.sh ──TCP──┐       │
└────────────────────────────────────┼───────┘
                                     ▼
              pi-relay.py (on the Mac, one connection, token)
                                     │ ssh
                                     ▼
                         sip-client -a control  (on the Pi: SIP, audio, headset)
```

| File | Role |
|---|---|
| `softphone/try/run-pi.sh` | Starts everything. Reads the Pi's serial number, makes a one-time token, starts the relay, runs the container |
| `softphone/try/pi-relay.py` | On this machine. Accepts **one** connection that starts with the token, runs `sip-client` on the Pi over ssh, and passes lines both ways. Exits when either side ends |
| `softphone/try/pi-client.sh` | Inside the container, in place of `sip-client`. Passes the launcher's pipes to the relay |
| `softphone/try/start.sh` | Uses `pi-client.sh` as the client when `PI_RELAY` is set; otherwise the local client as before |

The launcher needs no change: it starts "a client command" and joins its pipes,
and `pi-client.sh` is such a command. When the UI exits, the relay ends and the
client on the Pi gets end of file, hangs up and unregisters. When the client on
the Pi ends, the UI sees the pipe close, as with a local client.

## The data path, hop by hop

No file descriptor crosses a machine: each hop **copies bytes** from one stream
to the next, so the client on the Pi sees an ordinary pipe.

```text
Java UI ──stdout──▶ [commands pipe] ──▶ pi-client.sh (stdin)
                                          │ cat copies lines
                                          ▼
                                   TCP socket (fd 3)        container → this machine
                                          ▼
                              pi-relay.py
                                          │ two coroutines copy lines
                                          ▼
                              ssh -T root@pi "sip-client ... -a control"
                                          ▼  one encrypted TCP connection (an SSH channel)
                              sshd on the Pi ──▶ sip-client (stdin, stdout: pipes)
```

The events travel the same way in the opposite direction.

1. **Launcher:** unchanged. It makes its two pipes and starts `bash pi-client.sh`
   as the "client": that script's stdin is the `commands` pipe and its stdout the
   `events` pipe, as `sip-client`'s would be.
2. **`pi-client.sh`:** `exec 3<>/dev/tcp/host/port` opens the socket (a bash
   feature; the image has no `nc`). It sends one line, `<token> <role>`. Then
   `cat <&3 &` copies socket to stdout (events), and `cat <&4 >&3 &` copies stdin
   (commands) to the socket. A background job in a script gets `/dev/null` as
   stdin, so the real stdin is first saved as fd 4 with `exec 4<&0`. `wait -n`
   returns when either copier ends, and the other is then killed, so the launcher
   sees the "client" exit.
3. **`pi-relay.py`:** checks the token, starts `ssh -T` with its stdin and stdout
   as pipes, and copies whole lines both ways.
4. **ssh:** carries the remote program's stdin and stdout as one channel. `-T`
   means no terminal, so `sip-client` gets pipes, which pass its "pipe or
   terminal" check (`/dev/null` fails it).

Two things travel on their own: the client's **stderr** (the log) goes through
ssh to the terminal where `run-pi.sh` runs, and **end of file** travels by
closing. When the UI exits, `pi-client.sh` ends, the relay closes `ssh.stdin`,
the client on the Pi reads end of file, hangs up and unregisters: the same
shutdown as with a local launcher. Because the protocol is lines, the relay can
copy line by line and hide `ACCOUNT`, `CONNECT` and similar lines in its trace.

## The screen as a native Mac window (no browser, nothing installed)

Status: **written, not yet run on a Mac.** The browser route above stays the
tested reference.

Instead of a virtual screen shown in a browser, the Java screen can run as a
normal window on the Mac. **Nothing is installed on the Mac**: a separate
container builds a self-contained folder, and only that folder is copied out.

```sh
softphone/ui/mac/build.sh                                        # needs only Podman
softphone/ui/mac/out/softphone-ui/softphone-mac 192.168.1.10 in-media.duckdns.org:5080
```

What `build.sh` does (`softphone/ui/mac/Containerfile`):

| Step | Where | Result |
|---|---|---|
| Compile the UI (warnings are errors) | container | `app/` (the classes are the same on every system) |
| Download the macOS JavaFX jars | container | `fx/` |
| Download the macOS JDK (Eclipse Temurin) of the container JDK's version | container | `runtime/`, a Java for macOS, as the vendor signed it (not cut down: the macOS JDK has no `jmods` for `jlink`; a few hundred MB) |
| Add the runner and checksums | container | `softphone-mac`, `SHA256SUMS` |
| `podman cp` the folder out, check that `runtime/bin/java` is a macOS program | Mac | `softphone/ui/mac/out/softphone-ui/` |

The compiled classes are the same on every system, and the Java and JavaFX for
macOS are only downloaded, so a Linux container can assemble the folder. The
architecture is taken from `uname -m` (`arm64` or `x86_64`). The container cannot run or show
the result: the first run is on the Mac.

`softphone-mac` (Python 3, standard library only) replaces the launcher and the
relay on the Mac: it starts the screen with the bundled Java and
`ssh root@pi sip-client ...`, and copies the pipes between them, as in the
[data path](#the-data-path-hop-by-hop). **No port is opened on the Mac**, so the
"relay listens on all addresses" caveat below does not apply to this route. The
Wi-Fi screen's helper is `ssh root@pi wifi-helper`, started by the screen itself.
It reads `~/.sip/peers.env` for the peer list and supports `TRACE=1`.

### Guard rails: nothing is installed or built on the Mac

- **Rule** (`AGENTS.md`): no compilers, CMake or npm on the host; everything
  builds in a container.
- **`softphone/ui/mac/check-host-clean.sh`** reads the scripts that run on the
  Mac (`build.sh`, `run-mac.py`, `softphone/try/run-pi.sh`, `pi-relay.py`) and
  fails if one runs a package manager or build tool (`brew`, `pip`, `npm`,
  `apt`, `cmake`, `make`, `gcc`, `clang`, `javac`, `jlink`, `mvn`, `gradle`,
  `cargo`, `sudo`) or a Java from the system, or if `build.sh` writes into
  `/usr`, `/opt`, `/Library`, `/Applications` or `/etc`. `build.sh` runs it first.
  It is a text check, not a sandbox: it catches the usual slips, and it was
  tried against a script with `brew install` and `npm ci`.
- **The runner** uses only the Java inside the folder, never one from the system,
  checks every file against `SHA256SUMS` before starting, keeps JavaFX's cache
  inside the folder (`-Djavafx.cachedir`), and starts the screen with a minimal
  environment.
- **Limits:** the folder is not code-signed. Files copied out of a container carry
  no download mark, so macOS should not block it, but that is not yet verified.
  JavaFX unpacks its native libraries into `cache/` inside the folder.

## Why a relay and not a plain ssh from the container

On a Mac, the container runs in a virtual machine (Podman). Checked on this
machine: it cannot open port 22 on any other machine on the network (the
router's port 80 works), and it cannot reach a program on the Mac that listens
only on `127.0.0.1`. It can reach a program on the Mac that listens on all
addresses. So `ssh` runs on the Mac, and a small relay listening on all
addresses carries the lines between the container and it.

## Running it

Needs the Pi running the softphone image, on the same network, and `podman`.

```sh
softphone/try/run-pi.sh 192.168.1.10 in-media.duckdns.org:5080
```

Open `http://localhost:6080/vnc.html?autoconnect=true`. Peers come from
`~/.sip/peers.env` if it exists. The Pi's saved login (`/var/lib/softphone/account.lua`)
is used, so the Pi must already have one.

With the enrolment server as third argument, the screen asks for an activation
code and uses the Pi's own serial number (read from `/proc/device-tree/serial-number`):

```sh
softphone/try/run-pi.sh 192.168.1.10 in-media.duckdns.org:5080 https://in-media.duckdns.org
```

The serial must already be added on the server, with a code
([ENROLLMENT.md](../softphone/ENROLLMENT.md)). Remove the saved login on the Pi first.

Options (environment): `TRACE=1` prints the protocol lines with logins hidden;
`SIP_LOG_LEVEL=debug` shows every SIP message in the terminal; `PI_PORT` changes
the relay's port (default 7777). The client's log appears in the terminal where
`run-pi.sh` runs, because ssh passes the Pi's error output through.

## Command reference

Run from the repository root (`/Users/naushada/repo/stun`) unless noted. `PI` is
the Pi's address (`192.168.1.10` on Ethernet in these notes). In the commands
for the Pi, `ssh` uses the development image's empty root password, so add
these options: `O="-o PreferredAuthentications=none,password,keyboard-interactive -o NumberOfPasswordPrompts=0"`.

**Build and flash the image**

```sh
yocto/build.sh                                  # builds softphone-image (long; keep the Mac awake and plugged in)
yocto/build.sh shell                            # a shell with bitbake ready
yocto/flash-sd.sh --list                        # list removable disks
yocto/flash-sd.sh                               # flash to the auto-detected SD card (asks first, verifies)
yocto/flash-sd.sh --wifi-ssid NAME /dev/diskN   # also seed a Wi-Fi network (password asked, hidden)
IMAGE=/path/to.wic.bz2 yocto/flash-sd.sh        # a specific image
yocto/provision-wifi.sh --ssid NAME PI          # send Wi-Fi settings to a running Pi
```

The image lands in `yocto/build/raspberrypi3-64/images/raspberrypi3-64/`.

**Add a device on the VPS (activation code)** — on the VPS, not here:

```sh
sudo ENROL_SIP_DOMAIN=in-media.duckdns.org /usr/local/lib/softphone-enrol/devices.py add SERIAL "Name"   # prints the code once
sudo ENROL_SIP_DOMAIN=in-media.duckdns.org /usr/local/lib/softphone-enrol/devices.py list
sudo ENROL_SIP_DOMAIN=in-media.duckdns.org /usr/local/lib/softphone-enrol/devices.py reopen SERIAL      # new code after a reset or re-flash
sudo ENROL_SIP_DOMAIN=in-media.duckdns.org /usr/local/lib/softphone-enrol/devices.py revoke SERIAL
kamctl rm USER@in-media.duckdns.org                                                                       # remove a SIP user
```

**Run the screen on this Mac, client on the Pi**

```sh
# in a browser (container, virtual screen), http://localhost:6080/vnc.html?autoconnect=true
softphone/try/run-pi.sh PI in-media.duckdns.org:5080
softphone/try/run-pi.sh PI in-media.duckdns.org:5080 https://in-media.duckdns.org   # with enrolment: asks for the code
TRACE=1 softphone/try/run-pi.sh PI in-media.duckdns.org:5080                        # show protocol lines (logins hidden)
caffeinate -i softphone/try/run-pi.sh PI in-media.duckdns.org:5080                  # keep the Mac awake meanwhile

# as a native Mac window (nothing installed on the Mac)
softphone/ui/mac/build.sh
softphone/ui/mac/out/softphone-ui/softphone-mac PI in-media.duckdns.org:5080 [https://in-media.duckdns.org]
sh softphone/ui/mac/check-host-clean.sh                                              # the guard rail by hand
```

Do not edit `run-pi.sh` while it runs (the shell reads it as it goes).

**The other side of a call (`alice`, a container on this Mac)**

```sh
./scripts/launch.sh alice          # registers as alice; records what she hears to run-log/alice.wav
podman logs sip-alice              # her log
podman stop sip-alice
afplay run-log/alice.wav           # listen to the last recording (the next call overwrites it)
```

**Look at the Pi** (`ssh $O root@PI '...'`)

```sh
uptime; dmesg | grep -ci undervoltage            # reboots and undervoltage count (power supply!)
tr -d '\0' < /proc/device-tree/serial-number     # the serial number
ls -l /var/lib/softphone/                         # account.lua (login), wifi.lua (Wi-Fi), root only
journalctl -u softphone -n 50 --no-pager         # the service log (after the new image)
systemctl status softphone wpa_supplicant@wlan0
wpa_cli -i wlan0 status                          # Wi-Fi state
ip addr show wlan0; ip addr show eth0
aplay -l                                         # sound cards (headset is card 1)
amixer -c 1 sget Headset                         # volume and microphone gain
amixer -c 1 sset Headset capture 5               # microphone gain 0-8; use "playback N" for volume
amixer -c 1 sset Headset playback 21             # note: plain "cap 5" also changes playback
alsactl store 1                                  # keep the mixer settings
```

**Peer list** (from this Mac, uses `~/.sip/peers.env`)

```sh
set -a; . ~/.sip/peers.env; set +a
curl -s -u "$SOFTPHONE_PEERS_USER:$SOFTPHONE_PEERS_PASSWORD" "$SOFTPHONE_PEERS_URL"
```

**Git and tests**

```sh
podman build -t sofia:latest . && podman run --rm sofia:latest sh -c 'cd /app && ctest --test-dir build'   # C++ tests, in a container
git push origin main
```

## Limits and security

- **Development only.** The development image lets `root` log in over SSH with
  no password. Do not use this on a network you do not trust.
- **The relay listens on all addresses** of this machine while it runs (because
  the container can reach it no other way). Protection: a random token that the
  UI side must send first, **one connection only**, then it exits; it also gives
  up after 3 minutes if nobody connects. Anyone on the network who learned the
  token in that time could drive the phone, so run it on a network you trust.
- The token is passed to the container and the relay as program arguments, so
  other users of this machine could see it with `ps`.
- Logins typed on the screen pass through the relay (hidden in `TRACE` output)
  and are saved on the Pi in `/var/lib/softphone/account.lua`, readable only by root.
- **Wi-Fi:** the screen's Wi-Fi helper also runs on the Pi, over the same relay
  (`pi-client.sh wifi`; the relay starts `wifi-helper` over ssh, one at a time).
  The password typed on the screen passes through the relay (hidden in `TRACE`
  output) and `wifi-helper` keeps it in `/var/lib/softphone/wifi.lua`, root only;
  for a WPA2 network it holds the derived key, not the password (a WPA3 network
  needs the password itself). A saved network is re-applied by the UI at its start
  (`USE_SAVED`); a device that boots with no UI does not reconnect by itself yet.
- The screen is a software-drawn window in a virtual display, not the Pi's
  screen: it says nothing about how the UI performs on the Pi's hardware.

## Production builds do not use `~/.sip`

`~/.sip` (`peers.env`, `alice.env`, ...) holds development logins on the
developer's machine. `run-pi.sh`, `run.sh`, `launch.sh` and `docker-compose.yml`
read it; **the image build must not**. The Yocto build packs only tracked
repository files, and nothing under `yocto/` refers to `~/.sip`. A production
device gets its logins from enrolment and keeps them in
`/var/lib/softphone/account.lua` (root only). Keep it so: no login file, shared
password or `.env` file belongs in the repository or in an image.

## Record the results

| Check | Date | Result |
|---|---|---|
| Relay refuses a wrong token | 2026-12-06 | Yes |
| Container reaches the relay, lines pass to the Pi side (`ACCOUNT` hidden) | 2026-12-06 | Yes (Pi was off: ssh itself not run) |
| UI shows registered and the peer list | 2026-12-06 | Yes: "Ready", wheel with alice and bob; the Pi registered as `bob` through the relay |
| Call from the screen | 2026-12-06 | Yes: `CALL`, `CONNECTED`, `HANGUP`, "Call ended: hung up"; 15.6 s, 785 packets sent and 778 received on the Pi |
| Audio both ways, heard by a person | | Not done: nobody was at the headset |
| Hang up from the screen | 2026-12-06 | Yes |
| Wi-Fi screen on the Pi: scan, choose a network, type the password | 2026-12-06 | Yes: 2.4 GHz network, WPA2-PSK, `wpa_state=COMPLETED`, wlan0 address from the router next to Ethernet; saved in `wifi.lua`. Reboot and headless reconnect not tested |
| Activation of a fresh Pi (serial 00000000cbc8edf5, saved login removed) | 2026-12-06 | Yes: `NEED_ACCOUNT`, `ENROL`, registered under the serial, `CONFIRMED`; login saved root-only with `confirmed = "yes"`; the peer list shows the device name. A call from the new account was not repeated |
| Microphone capture on the Pi | 2026-12-06 | **Open:** `capture_dry=237` (about 4.7 s of 15.6 s without microphone data), where the earlier command-line call had no such gaps. Repeat before trusting; the Pi had just booted and had reported undervoltage |
