# Production image with Yocto (Poky)

Status: **design only. No layer or recipe exists yet and nothing has been
built with Yocto.**

## 1. Decision

Production runs on a Linux image built with Yocto, using the Poky reference
distribution. The containers (`Dockerfile`) remain for development and tests.

## 2. Proposed layout

```text
yocto/
├── SPEC.md
└── meta-softphone/            # our layer
    ├── conf/layer.conf
    ├── recipes-sip/           # sip-client from modules/sip
    ├── recipes-softphone/     # C launcher, Java UI, systemd unit
    └── recipes-core/images/   # the softphone image
```

Poky and third-party layers are fetched at pinned revisions, not copied into
this repository. Downloads and build output stay out of Git.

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
2. Yocto release to pin.
3. Sound hardware: on-board codec, USB headset, other.
4. Display and the hardware for the wheel (section 7; not explored yet).
5. Java 25 and JavaFX are decided (see [the softphone spec](../softphone/SPEC.md)).
   Which layer provides them, and whether they fit the board's memory and
   storage, is open.
6. How devices are updated in the field.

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

