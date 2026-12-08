# Production image with Yocto (Poky)

Status: **the image builds and runs on a Raspberry Pi 3B** (SIP registration,
enrolment, a call and Wi-Fi were verified; see
[rpi-verification](../docs/rpi-verification.md)). The layer `meta-softphone` has
the softphone recipes. Not yet tested on a Pi: the boot service (`softphone.service`).

## 1. Decision

Production runs on a Linux image built with Yocto, using our own distribution
(`softphone-distro`) on top of Poky. The build setup is adapted from the `iot`
repository's `yocto/` directory and shares its download and shared-state caches.
There is no firmware update mechanism (no RAUC): a device is updated by
reflashing the card or installing a package over SSH. The containers (`Dockerfile`) remain for development and tests.

## 2. Layout and build

```text
yocto/
├── build.sh, Containerfile, entrypoint.sh   # container build
├── flash-sd.sh                              # write the image to an SD card
└── meta-softphone/
    ├── conf/                  # layer and distribution
    ├── recipes-core/          # fstab, the softphone image
    ├── recipes-sip/           # to add: sip-client from modules/sip
    └── recipes-softphone/     # to add: C launcher, Java UI, systemd unit
```

Run `yocto/build.sh`, then `yocto/flash-sd.sh`. Poky and the other layers are
fetched at the revisions pinned in `Containerfile`. Output goes to
`yocto/build/`, which stays out of Git.

The minimal image has SSH, Ethernet (DHCP) and USB audio tools. It is a
**development image: root has an empty password.**

## 3. What the image needs

Layer and recipe availability below is **to be checked** against the chosen
Yocto release.

| Needed | Used by |
|---|---|
| OpenSSL, libevent, Lua | framework and configuration |
| Sofia-SIP | SIP signalling |
| oRTP and bctoolbox (probably our own recipes) | RTP |
| ALSA library, drivers for the sound hardware | microphone and speaker |
| Java runtime (an extra Java layer) | softphone UI |
| Display stack for the UI toolkit | softphone UI |
| Time synchronisation (chrony), CA certificates | logs, HTTPS peer list |

## 3a. Packages in the image

`yocto/meta-softphone/recipes-core/images/softphone-image.bb`. Names checked
against the pinned layers (poky, meta-openembedded, meta-raspberrypi).

| Package | Why | Since |
|---|---|---|
| `softphone` | `sip-client`, `softphone-launcher`, `wifi-helper`, `web-bridge`, the page, configuration, boot services, journal and sound-card settings | first image (the web bridge and services: next) |
| `softphone-wifi` | Wi-Fi at boot: base `wpa_supplicant` config, seed, `systemd-networkd` for `wlan0` | first image |
| `alsa-utils`, `kernel-modules` | `arecord`/`aplay`/`amixer`; the USB audio driver | first image |
| `ca-certificates` | HTTPS to the peer list and enrolment | first image |
| `vim` | an editor on the device | next image |
| `evtest` | check what the wheel or encoder sends | next image |
| `iproute2` | the full `ip` command (BusyBox's lacks `-br` and more) | next image |
| `iw`, `rfkill` | Wi-Fi diagnostics | next image |
| `wireless-regdb-static` | regulatory database, so `country=IN` takes effect | next image |
| `usbutils` | `lsusb`: the headset and later USB parts | next image |
| `i2c-tools`, `libgpiod-tools` | bring-up of an encoder, GPS and I2C parts. `ENABLE_I2C = "1"` (distro conf) turns on the I2C bus 1 for the OLED bonnet | next image |
| `strace`, `ethtool`, `htop`, `less` | debugging on the device | next image |
| `openssh-sftp-server` | `scp` and `sftp` to the device | next image |
| `tzdata` | time zones | next image |

The debugging and bring-up tools are for development: a production image would
drop them (and `debug-tweaks`, which allows root login without a password).

**Deliberately not in yet:**

- **A kiosk browser for the on-device screen (Cog with WPE WebKit):** not in
  our layers; it needs `meta-webkit` and a graphics stack (OpenGL, DRM, perhaps
  Wayland), which `softphone-distro` currently removes. Decide together with the
  display, after the web UI (`modules/web`) has been tried against the Pi.
- **`mesa`, `weston`, `kmscube`:** the same graphics stack decision.
- **Java and JavaFX:** only if the Java screen is to run on the device; the web
  UI would make it unnecessary. See [remote-ui](../docs/remote-ui.md).
- **`userland` (`vcgencmd`):** it needs `libegl-mesa`, so the graphics stack. The
  undervoltage flags are readable without it:
  `cat /sys/devices/platform/soc/soc:firmware/get_throttled` (`0x50005` means
  under-voltage now and since boot, and throttled).
- **`tcpdump`:** it is in `meta-networking`, a part of meta-openembedded that is
  not added to the build. Add that layer if packet captures on the device are needed
  (captures can also be made on the Mac or the server).
- **`chrony`:** `systemd-timesyncd` should already keep the time; to be checked
  on a booted image before adding a second time service.

## 4. Work needed in this repository

- Done: `cmake --install` puts `sip-client`, `stun-client`, `stun-server` and
  `turn-server` in `bin/`, and the production configs in `share/stun/config/`.
  A recipe or systemd unit passes the config path (`sip-client -c ...`) or
  copies it under `/etc`.
- Programs must cross-compile; tests that run during the build must not be
  required.
- `lua5.4` is looked up first, then `lua`: check the name the image provides,
  and the version.
- A systemd unit that starts the launcher and restarts it on failure.
- Run as an unprivileged user in the `audio` group, not root.

## 5. Configuration and secrets

- The account and password must **not** be built into the image.
- Proposed: an environment file on the device, readable only by the service
  user, loaded by the systemd unit (`EnvironmentFile=`). Variables as in the
  [configuration reference](../docs/configuration.md).
- **No keyboard on the device:** nobody logs in. The same file also holds the
  peer list login (`SOFTPHONE_PEERS_USER`, `SOFTPHONE_PEERS_PASSWORD`) and
  `SOFTPHONE_PEERS_URL` and `SOFTPHONE_SELF` (see
  [the softphone spec](../softphone/SPEC.md)). Give each device its own login,
  so a lost one can be cut off alone.
- Open: how that file is created on a new device.

## 6. Open questions

1. *Decided:* Raspberry Pi 3B (section 8).
2. *Decided:* Scarthgap (5.0 LTS).
3. Sound hardware: on-board codec, USB headset, other.
4. Display and the hardware for the wheel (section 7; not explored yet).
5. Java 25 and JavaFX are decided (see [the softphone spec](../softphone/SPEC.md)).
   Which layer provides them, and whether they fit the board's memory and
   storage, is open.
6. *Decided:* no update mechanism for now (section 1).

## 7. Wheel hardware

Status: **not explored; nothing here has been tried on hardware.** The wheel
works like a BlackBerry thumb wheel: roll to move through the peers, press to
call and press again to hang up.

### What the UI accepts

| Wheel action | Input |
|---|---|
| Roll one notch | One scroll-wheel step, or the Up/Down arrow key |
| Press (call, or hang up) | Enter key, or middle mouse button with the pointer over the wheel |

### Options

| Hardware | Effort | Notes |
|---|---|---|
| USB knob or macro pad | Lowest | Good for a first trial. It must be able to send Up, Down and Enter, or scroll and middle button. Many default to volume control, which the UI ignores. |
| Rotary encoder with push switch on GPIO pins | Moderate | Suits a finished device. Linux `rotary-encoder` and `gpio-keys` drivers, set up in the board's device tree. |
| Microcontroller reading the encoder, acting as a USB keyboard | Moderate | Works with any board; adds a part and its firmware. |

### Check before buying

- **Push switch:** not every encoder has one.
- **Detents:** one click should give one step. Some encoders send two or four
  counts per click, which would skip peers unless the driver matches.
- **Pins:** the GPIO option needs two free inputs for rotation and one for the
  press.
- **Bounce:** cheap mechanical encoders can send false steps; filtering or a
  better part may be needed.

### Verifying a device

Plug it into a Linux machine, run `sudo evtest`, pick the device, then roll and
press it. Compare the reported events with the table above.

With GPIO, prefer arrow keys if the driver can send them. A device that only
scrolls may not behave like a mouse on every display stack: test it on the one
chosen.

Choose the board first (question 1): it decides which options are practical.

## 8. Target board: Raspberry Pi 3B

Nothing below has been built or tried.

- 64-bit quad-core Cortex-A53, 1 GB RAM.
- Board support from the `meta-raspberrypi` layer; machine `raspberrypi3-64`
  (proposed, so that 64-bit Java and JavaFX can be used).
- **No microphone input:** the 3.5 mm jack is output only. A USB headset or USB
  sound card is needed.
- The GPIO header can take the wheel's rotary encoder and switch (section 7).
- To check early: that Java 25 and JavaFX are available for the chosen release
  and fit comfortably in 1 GB with the chosen display.
- The build needs a Linux machine with plenty of disk space (often 100 GB or
  more) and memory.

