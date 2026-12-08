# Verifying the softphone on a Raspberry Pi 3B

Status: **partly done on the real Pi, with the Yocto image** (results at the end).
Everything runs **natively on the Pi** (plain programs under systemd): there is no
Docker or Podman on the device. Containers are used only on the Mac, for builds
and tests. Background: [yocto/SPEC.md](../yocto/SPEC.md),
[softphone/SPEC.md](../softphone/SPEC.md), [remote-ui](remote-ui.md) (commands).

Needed: the image flashed to an SD card, a **5 V 2.5 A power supply** (a weaker
one makes the Pi reset and drop off the network: seen repeatedly), a USB headset
or sound card (the Pi has no microphone input), Ethernet, and SSH from the Mac.
The development image lets `root` log in with no password: use only on a trusted
network.

## 1. Image and basics

```bash
yocto/build.sh && yocto/flash-sd.sh          # on the Mac; see the command reference in remote-ui.md
ssh root@PI 'uname -m; date; dmesg | grep -ci undervoltage'     # aarch64; a sensible date; 0 undervoltage events
```

Certificates need the right time. Programs in the image: `/usr/bin/sip-client`,
`softphone-launcher`, `wifi-helper`, and configuration in `/usr/share/stun/config/`.

## 2. Peer list

```bash
curl -i -u softphone https://yourname.duckdns.org/peers.txt     # from the Mac
```

Expect `200`, and one line per registered user
(see [the peer list service](../server/peerlist/README.md)).

## 3. SIP registration

On the Pi, in an interactive terminal (`ssh -t root@PI`): the client needs a pipe
or terminal as input, and `/dev/null` makes it exit:

```bash
SIP_SERVER=VPS_NAME:5080 SIP_ACCOUNT_FILE=/var/lib/softphone/account.lua \
  sip-client -c /usr/share/stun/config/sip-device.lua -a control
```

Note: `-a control` rejects incoming calls with `486`; to receive calls run `-a serve` with the wrapper in [docs/cisco-7941/BRINGUP.md](cisco-7941/BRINGUP.md) (section "A call from the Cisco to the Pi").

Expect `NEED_ACCOUNT` the first time. Either type `ACCOUNT bob <password>` (it
shows on screen), or enrol with an activation code
([ENROLLMENT.md](../softphone/ENROLLMENT.md)); then expect `REGISTERED`. Run it
again: it registers by itself. The login is saved in `/var/lib/softphone/account.lua`
(root only).

## 4. Sound

```bash
arecord -l; aplay -l                       # is the headset listed? (card 1 here)
arecord -d 5 -f cd test.wav && aplay test.wav
```

`AUDIO_DEVICE=default` uses the ALSA default card. The next image makes a USB
sound card the first card (`/etc/modprobe.d/softphone-audio.conf`: `snd-usb-audio
index=0`), so the headset is the default; the Pi tested so far had its default set
by hand in `/etc/asound.conf`. Call another client with
`CALL sip:alice@VPS_NAME:5080` and check both directions and that the log shows
`microphone opened`. If the voice is quiet, raise the capture gain:
`amixer -c 1 sset Headset capture 5` (0 to 8; use `capture`, not `cap`, which
also changes playback).

## 5. Wi-Fi

Keep Ethernet connected meanwhile. The Pi 3B has **2.4 GHz only**.

From the next image, the Pi runs `wpa_supplicant@wlan0` with a base configuration written at boot
(`/etc/wpa_supplicant/wpa_supplicant-wlan0.conf`, control socket for root only);
the Pi tested so far has it by hand.
Then `wifi-helper` works with its defaults:

```bash
wifi-helper          # type the commands below; the saved network is /var/lib/softphone/wifi.lua
```

| Type | Expect |
|---|---|
| (start) | `NEED_NETWORK` the first time |
| `SCAN` | `NETWORK <name in hex> <signal> <open or secured>` lines, then `SCAN_END` |
| `CONNECT <hex> <password>` | `CONNECTED`; with a wrong password `FAILED wrong password` |
| `USE_SAVED` | `CONNECTED` |

Hex of a network name: `printf 'name' | xxd -p`. The helper does not ask for an
IP address; `systemd-networkd` does: check with `ip addr show wlan0`. The screen
does all this with a list and a password prompt, also from the Mac
([remote-ui](remote-ui.md)).

## 6. Starting at boot

The image has `softphone.service` (runs the client unattended in **serve** mode: registers with the saved login and answers incoming calls; `SOFTPHONE_ACTION=control` in `/etc/softphone/softphone.env` gives the command mode instead; waits for the
server name to resolve, restarts if it ends) and `softphone-wifi-connect.service`
(joins the saved network), and keeps a 50 MB journal across reboots:
`journalctl -u softphone`. Not yet tested: see the results.

## 7. Wheel

Not done. The image has no `evtest` yet; add it to the image to check which
events a knob or encoder produces, against [yocto/SPEC.md §7](../yocto/SPEC.md).

## 8. The screen

Java is not on the Pi yet, and the display stack is open. Meanwhile the screen
runs on the Mac (in a browser or as a native window) with the client on the Pi:
[remote-ui](remote-ui.md). The interface is also tested in containers
(`softphone/e2e/run.sh`).

## Ideas, not started

- **Calls without rtpengine on the same network (2026-12-06, not done).** Kamailio
  sends all call audio through rtpengine. Both clients advertise their public
  (STUN) address, so a direct call between two devices behind one router would
  need hairpin NAT on the router. A device in a container on a Mac sits behind a
  further NAT (`192.168.127.x`) and cannot be reached directly. It would need: a
  Kamailio rule to skip rtpengine (on the VPS), a second device on the LAN, and
  perhaps the local address in the call setup. Judged low priority: rtpengine
  is the production path. A cheap first check: does the router support hairpin
  NAT (UDP from the Pi to the router's public address)?

## Older route, not used: Raspberry Pi OS with Docker

The first plan was Raspberry Pi OS Lite 64-bit with Docker (`sudo apt install
docker.io`), the `sofia` image copied over (`podman save sofia:latest | ssh
PI 'sudo docker load'`) and the programs run in containers
(`docker run --network host -v ~/softphone-data:/data ... ./build/sip-client ...`,
`--device /dev/snd` for sound, `-v /run/wpa_supplicant:/run/wpa_supplicant`
for `wifi-helper`). `scripts/provision-pi.sh` copies settings to such a Pi. It was
replaced by the Yocto image, where the programs are native; the steps above
replace this route. Keep it only as a way to try something on a stock Pi.

## Record the results

| Check | Date | Result |
|---|---|---|
| Image boots, Ethernet, SSH | 2026-12-05 | Yes (Yocto image, `raspberrypi3-64`) |
| Peer list | 2026-12-06 | Yes: served to the screen; the enrolled Pi shows by its device name |
| Registration | 2026-12-06 | Yes: with a typed login, and by activation (own login, `CONFIRMED`) |
| Sound, both directions | 2026-12-06 | Yes: Jabra headset detected, local record and play, call with `alice` both ways, clear. Microphone was quiet at gain 2, raised to 5. `capture_dry` shows about 30% of ticks without microphone data: **open** |
| Wi-Fi | 2026-12-06 | Yes: scan, connect to a 2.4 GHz WPA2 network, address from the router, saved. Reconnect after a reboot **not tested** |
| Starting at boot (`softphone.service`) | | Not tested: the image is being built; the Pi reset repeatedly on a weak power supply |
| Wheel | | Not done |
| Screen on the Pi itself | | Not done (screen runs on the Mac) |

