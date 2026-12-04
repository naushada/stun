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
- Open: how that file is created on a new device.

## 6. Open questions

1. Target board and CPU (this selects the board support layer).
2. Yocto release to pin.
3. Sound hardware: on-board codec, USB headset, other.
4. Display and the control that drives the wheel.
5. Which Java runtime and UI toolkit, given the board's memory and storage.
6. How devices are updated in the field.
