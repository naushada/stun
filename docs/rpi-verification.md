# Verifying the softphone on a Raspberry Pi 3B

Status: **a plan. None of these steps has been run on a Pi.** Note what differs
and correct this page. Background: [yocto/SPEC.md](../yocto/SPEC.md),
[softphone/SPEC.md](../softphone/SPEC.md).

Use Raspberry Pi OS Lite **64-bit** for these checks; the Yocto image does not
exist yet. Needed: a USB headset or sound card (the Pi has no microphone input),
network, SSH, and Docker (`sudo apt install docker.io`).

## 1. Basics

```bash
uname -m            # aarch64
timedatectl         # "System clock synchronized: yes" (certificates need it)
```

## Copy the settings to the Pi

From the machine that has `~/.sip/peers.env`, with SSH access to the Pi:

```bash
scripts/provision-pi.sh -n -s VPS_IP:5080 PI_USER@PI    # show, without connecting
scripts/provision-pi.sh    -s VPS_IP:5080 PI_USER@PI
```

It writes `~/softphone-data/softphone.env`, readable by that user only. Use the
file in step 4 with `--env-file ~/softphone-data/softphone.env` in place of the
two `-e` options. `-i` also copies the image (step 3), and `-f PI_USER@OLD_PI`
moves the saved SIP and Wi-Fi logins when replacing a device. All options:
`scripts/provision-pi.sh -h`.

Not covered: installing packages, Wi-Fi and audio configuration of the system,
and starting the softphone at boot. Those belong to the production image.

## 2. Peer list

```bash
curl -i -u softphone https://yourname.duckdns.org/peers.txt
```

Expect `200`, and one line per registered user
(see [the peer list service](../server/peerlist/README.md)).

## 3. Programs

The Pi has 1 GB of memory: build on an ARM64 machine (an Apple Silicon Mac
produces ARM64 images) and copy the image over.

```bash
podman build -t sofia:latest .                              # on the Mac
podman save sofia:latest | ssh PI_USER@PI 'sudo docker load'
```

## 4. SIP registration

On the Pi, with no password on the command line:

```bash
mkdir -p ~/softphone-data && chmod 700 ~/softphone-data
sudo docker run --rm -it --network host -v ~/softphone-data:/data \
  -e SIP_SERVER=VPS_IP:5080 -e SIP_ACCOUNT_FILE=/data/account.lua \
  sofia:latest ./build/sip-client -c config/sip-device.lua -a control
```

Expect `NEED_ACCOUNT` the first time. Type `ACCOUNT bob <password>` (it shows on
screen) and expect `REGISTERED`. Run it again: it should register by itself.

## 5. Sound

```bash
arecord -l; aplay -l                       # is the headset listed?
arecord -d 5 -f cd test.wav && aplay test.wav
```

Then repeat step 4 adding `--device /dev/snd -e AUDIO_DEVICE=default`, and call
another client with `CALL sip:alice@VPS_IP:5080`. Check both directions and
that the log shows `microphone opened`. Only the system default device can be
chosen, so the headset may have to be made the default.

## 6. Wi-Fi

Keep a wired connection meanwhile: this changes the Pi's Wi-Fi.

`wifi-helper` needs `wpa_supplicant`'s control socket. Raspberry Pi OS normally
manages Wi-Fi with NetworkManager, which does not offer it as needed: stop it
for `wlan0` and run `wpa_supplicant` with this in its configuration:

```text
ctrl_interface=DIR=/run/wpa_supplicant GROUP=netdev
```

```bash
mkdir -p ~/softphone-data
sudo docker run --rm -it --network host \
  -v /run/wpa_supplicant:/run/wpa_supplicant -v /tmp:/tmp -v ~/softphone-data:/data \
  sofia:latest ./build/wifi-helper -i /run/wpa_supplicant/wlan0 -f /data/wifi.lua
```

| Type | Expect |
|---|---|
| (start) | `NEED_NETWORK` the first time |
| `SCAN` | `NETWORK <name in hex> <signal> <open or secured>` lines, then `SCAN_END` |
| `CONNECT <hex> <password>` | `CONNECTED`; with a wrong password `FAILED wrong password` |
| `USE_SAVED` | `CONNECTED` |

Hex of a network name: `printf 'name' | xxd -p`. The helper does not request an
IP address: check with `ip addr show wlan0` that a DHCP client does.

## 7. Wheel

```bash
sudo apt install evtest && sudo evtest
```

Rolling and pressing should give the events listed in
[yocto/SPEC.md §7](../yocto/SPEC.md).

## 8. The screen

Not covered yet: Java 25 with JavaFX on the Pi, and which display stack runs it,
are still open. Until then the user interface is tested in containers
(`softphone/e2e/run.sh`). The screen can also run on another machine while the
client runs on the Pi: [remote-ui](remote-ui.md).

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

## Record the results

| Check | Date | Result |
|---|---|---|
| Peer list | | |
| Registration | | |
| Sound, both directions | | |
| Wi-Fi | | |
| Wheel | | |
