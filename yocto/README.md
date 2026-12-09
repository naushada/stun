# Building the image and flashing it to an SD card (macOS)

The commands below run in `yocto/`. The design is in [SPEC.md](SPEC.md). Nothing
here is run for you: flashing erases the card.

**Read first**

- The image is for a **Raspberry Pi 3B** (`MACHINE=raspberrypi3-64`).
- It is a **development image**: `root` logs in over SSH with an **empty
  password** (`debug-tweaks` in `softphone-image.bb`). Do not put it on a network
  you do not trust.
- Use a **5 V 2.5 A** power supply. A weaker one makes the Pi throttle and the
  audio and Wi-Fi misbehave.
- An SD card of 8 GB or more. Everything on it is destroyed.

## 1. Build the image

Podman is used, else Docker (`build.sh` picks the one it finds).

```sh
./build.sh                       # softphone-image for raspberrypi3-64 (long the first time)
TARGET=alsa-utils ./build.sh     # one recipe only
SSTATE_MIRROR=1 ./build.sh       # also use the public shared-state mirror (faster first build)
MACHINE=raspberrypi3-64 ./build.sh
./build.sh shell                 # a shell with bitbake ready, for debugging a build
```

- The source is the **working tree** of this repository (tracked and new files,
  not ignored ones), packed into `build/stun-src.tar.gz`. Uncommitted changes are
  in the image.
- The download and shared-state caches are the `iot` repository's volumes
  (`iot-yocto-downloads`, `iot-yocto-sstate`). Removing them costs that build its
  cache too.
- The result is `build/raspberrypi3-64/images/raspberrypi3-64/softphone-image-raspberrypi3-64.rootfs.wic.bz2`
  (a symlink to the newest build).
- If a build fails, the container `softphone-build-raspberrypi3-64` is kept so its
  logs can be copied out: `podman cp softphone-build-raspberrypi3-64:/home/builduser/yocto/build/tmp/work ./work-logs`.

## 2. Find the SD card

Put the card in the Mac's reader (or a USB reader), then:

```sh
./flash-sd.sh --list             # removable and external disks, with size and name
diskutil list external physical  # the same, from macOS itself
diskutil info /dev/disk4         # check one: size, "Removable Media", "Device Location"
```

Write down the **whole disk** name, such as `/dev/disk4`, not a partition such as
`/dev/disk4s1`. A card in the built-in reader may say `Device Location: Internal`
and `Removable Media: Removable`: that is still the card. If the size or name is
not what you expect, **stop**. Writing to the wrong disk destroys it.

## 3. Flash it with `flash-sd.sh`

```sh
./flash-sd.sh                        # find the card by itself (refuses if there are two or more)
./flash-sd.sh /dev/disk4             # a given whole disk
./flash-sd.sh --yes /dev/disk4       # no "type yes" question (for scripts)
./flash-sd.sh --no-format /dev/disk4 # do not wipe the partition table first
./flash-sd.sh --no-verify /dev/disk4 # do not read the card back afterwards (faster)
./flash-sd.sh --force /dev/disk4     # allow an internal, fixed disk. Almost never right
./flash-sd.sh --help
```

Environment variables:

```sh
IMAGE=/path/to/other.wic.bz2 ./flash-sd.sh /dev/disk4   # not the newest build
MACHINE=raspberrypi3-64 ./flash-sd.sh /dev/disk4        # the build directory to look in
```

What it does, in order: shows a plan (image, build time, target, size) and asks you
to type `yes`; unmounts the disk; clears the first 16 MiB; writes the image
through the raw node `/dev/rdiskN` (much faster than `/dev/diskN`); **reads the
card back and compares a SHA-256 with the image**; optionally adds the Wi-Fi seed
(section 4); ejects. It uses `sudo`, so it asks for your Mac password.

It refuses internal or system disks unless `--force`, and a partition instead of
a whole disk.

Progress: with `pv` installed (`brew install pv`) you get a bar. Without it the
script sends `dd` an info signal every 5 s (the same as pressing **Ctrl-T**).

### Wi-Fi settings on the card (optional)

The Pi has Ethernet. For Wi-Fi from the first boot, give the network name; the
password is asked for **without showing it**:

```sh
./flash-sd.sh --wifi-ssid MyNetwork /dev/disk4
./flash-sd.sh --wifi-ssid MyNetwork --wifi-country IN /dev/disk4     # two capital letters, default IN
WIFI_PSK='the password' ./flash-sd.sh --wifi-ssid MyNetwork /dev/disk4   # from the environment
./flash-sd.sh --wifi-ssid MyNetwork --wifi-psk-file ~/.wifi-pw /dev/disk4   # first line of a file (chmod 600)
```

Never put the password on the command line: other users can see it. The
script turns it into a **derived key** and writes `wifi-seed.conf` on the card's
boot partition. On first boot the Pi moves it to a root-only file and removes the
copy on the boot partition. It is not in the image. WPA2-personal networks only
(2.4 GHz).

The country code matters: a wrong one can make the Pi refuse channels.

### Keep a device's login across a reflash (optional)

A reflash erases the Pi's saved login, so it would need its activation code again. To keep it,
save it from the running device before flashing, and put it on the new card:

```sh
./pull-account.sh <pi-address> ~/softphone-kitchen.lua      # a path outside this repository
./flash-sd.sh --account ~/softphone-kitchen.lua /dev/disk4
```

- The file holds the device's passwords. It is made readable by you only, is refused if it exists or if
  the path is inside the repository, and must not be shared or committed.
- `flash-sd.sh` checks it first (`account-seed.py`: it must be exactly a login the client wrote, never
  run as Lua) and writes it to the boot partition as `account-seed.lua`. On first boot
  `softphone-account-seed.service` checks it again, moves it to the root-only login file and removes the
  copy on the card. It is not in the image. A bad seed is ignored and removed, and the boot goes on.
- It works only while the device is still **active on the server**. If you ran `devices.py reopen` or
  `revoke` for it, the saved login no longer works: use the new activation code on the page instead.
- It can be combined with `--wifi-ssid`.

### If the seeds did not reach the card

`flash-sd.sh` reads each seed back after writing it and ends with a summary (`Wi-Fi seed: written`,
`Account: written`). If a seed you asked for is missing it says so and exits with an error; the card still
boots, without the Wi-Fi or the login. Earlier versions could stop at that step with no message at all (macOS
had not yet seen the card's partitions). You do not have to reflash: put the seed on the running Pi and reboot.
The Pi uses it at the next boot and removes it.

```sh
# Wi-Fi (the password from a file outside the repository; the seed holds a derived key, not the password)
WIFI_SSID=MyNetwork WIFI_COUNTRY=IN WIFI_PSK="$(head -n 1 ~/.wifi-pw)" python3 -I wifi-seed.py \
  | ssh root@<pi-address> 'cat > /boot/wifi-seed.conf && sync'
# the saved login (see "Keep a device's login")
python3 -I account-seed.py ~/softphone-<name>.lua | ssh root@<pi-address> 'cat > /boot/account-seed.lua && sync'
ssh root@<pi-address> reboot
```

A network that shows `[TEMP-DISABLED]` in `wpa_cli -i wlan0 list_networks`, with `WRONG_KEY` in
`journalctl -u wpa_supplicant@wlan0`, was given a wrong password: write the seed again.
With `sudo`, a variable on the command line is dropped: use `--wifi-psk-file`, or `sudo WIFI_PSK=... ./flash-sd.sh`.

## 4. Without `flash-sd.sh`: by hand

Only if the script does not work for you. **Every command below needs the right
disk number.**

```sh
diskutil list external physical           # find the card: /dev/disk4 here
diskutil unmountDisk /dev/disk4           # unmount all its volumes
bzcat softphone-image-raspberrypi3-64.rootfs.wic.bz2 | sudo dd of=/dev/rdisk4 bs=4m
# Ctrl-T prints dd's progress. With pv:  bzcat ... | pv | sudo dd of=/dev/rdisk4 bs=4m
sync
diskutil eject /dev/disk4
```

- Use `bs=4m` (lowercase `m`) on macOS: BSD `dd` does not take `4M`. There is no
  `status=progress` either.
- Write to `/dev/rdisk4`, not `/dev/disk4`. The raw node is faster. If `dd` says
  `Operation not permitted` on `/dev/disk4`, that is why.
- `Resource busy` means something still has the disk mounted: run
  `diskutil unmountDisk` again, and quit anything that is browsing the card.
- If the terminal gets `Operation not permitted` even with `sudo`, give the
  terminal app **Full Disk Access** (System Settings, Privacy & Security).

Without `bzcat` on a pipe (two steps):

```sh
bunzip2 -k softphone-image-raspberrypi3-64.rootfs.wic.bz2    # makes ...rootfs.wic, keeps the .bz2
sudo dd if=softphone-image-raspberrypi3-64.rootfs.wic of=/dev/rdisk4 bs=4m
```

Check the write by hand (as the script does):

```sh
bzcat IMAGE.wic.bz2 | wc -c                                      # the image size in bytes: N
bzcat IMAGE.wic.bz2 | shasum -a 256                              # what it should be
sudo dd if=/dev/rdisk4 bs=1048576 count=$(( (N + 1048575) / 1048576 )) | head -c N | shasum -a 256
```

The two hashes must be equal.

## 5. With a graphical tool

- **balenaEtcher**: choose the `.wic.bz2` (it reads `.bz2`), choose the card, Flash.
- **Raspberry Pi Imager**: *Choose OS*, *Use custom*. If it does not list the
  file, decompress it first (`bunzip2 -k`) and rename `.wic` to `.img`. Do **not**
  use its OS customisation (Wi-Fi, user, SSH): this image does not read it. Use
  `--wifi-ssid` above, or `provision-wifi.sh` later.

These tools do not verify against our hash and do not add the Wi-Fi seed.

## 6. First boot

For the whole path from a flashed card to a registered phone (activation code, Wi-Fi,
the web page over SSH) see [../softphone/ONBOARDING.md](../softphone/ONBOARDING.md).

1. Eject the card, put it in the Pi, plug in the Ethernet cable, then the power.
2. Wait about a minute. Find the address: your router's client list, or
   `ping raspberrypi.local` / `dns-sd -B _ssh._tcp`. Do not guess: an address you
   know may belong to another device (a Cisco phone answers pings but has no SSH).
3. Log in (`PI` stands for the address you found, here and below). The password is empty:

   ```sh
   ssh root@PI
   ```

4. After a **reflash** the Pi has a new host key and `ssh` refuses with
   `REMOTE HOST IDENTIFICATION HAS CHANGED`. That is expected for the same address:

   ```sh
   ssh-keygen -R PI
   ```

5. Check:

   ```sh
   ssh root@PI 'uname -m; date; dmesg | grep -ci undervoltage'   # aarch64; a sensible date; 0
   ssh root@PI 'systemctl is-active softphone'
   ```

More checks: [docs/rpi-verification.md](../docs/rpi-verification.md).

## 7. Wi-Fi later, on a running device

```sh
./provision-wifi.sh --ssid MyNetwork [--country IN] PI
WIFI_PSK='...' ./provision-wifi.sh --ssid MyNetwork PI
ssh root@PI 'iw dev wlan0 link; ip -4 -br addr show dev wlan0'
```

It uses the same first-boot service as the flash script and sends only the derived
key.

## 8. The softphone settings on the device

`/etc/softphone/softphone.env` (edit on the Pi, then `systemctl restart softphone`):

| Setting | Meaning |
|---|---|
| `SOFTPHONE_ACTION=web` | the default: serves the web page (Wi-Fi, activation code, calls, Accept and Decline for an incoming call) |
| `SOFTPHONE_ACTION=serve` | no page: registers and answers every incoming call, takes no commands |
| `SOFTPHONE_OLED=1` | start `oled-ui` for the OLED bonnet (needs web mode; incoming calls ring instead of auto-answering). See [../modules/oled/README.md](../modules/oled/README.md) |
| `SOFTPHONE_AUTOANSWER=1` or `0` | web: answer an incoming call at once, or let it ring until Accept. Unset: at once when no display is connected |
| `SOFTPHONE_WEB_ADDRESS`, `SOFTPHONE_WEB_PORT` | web mode: `127.0.0.1` and `8080`. Another address needs a token in `/var/lib/softphone/web-token` |
| `SOFTPHONE_ENROL=https://...` | web mode: the enrolment and peer list server |

To see the page from the Mac when it listens on `127.0.0.1`:

```sh
ssh -L 8080:localhost:8080 root@PI     # then open http://localhost:8080/
```

**OLED bonnet (I2C).** An image built after 2026-12-08 turns on I2C bus 1. With the bonnet on
the header, on the Pi:

```sh
ls /dev/i2c-1                 # the bus exists
i2cdetect -y 1                # a device at 3c (the screen) is shown as 3c
gpiodetect                    # gpiochip0 for the buttons
```

No `/dev/i2c-1`: check `grep i2c /boot/config.txt` (it must say `dtparam=i2c_arm=on`) and
`lsmod | grep i2c`. To use the bonnet set `SOFTPHONE_OLED=1` in `softphone.env` and restart (see the table in section 8).

An image built before the web bridge was added has no `/usr/bin/web-bridge`:
rebuild (section 1) and reflash.

## 9. Problems

| What you see | What to do |
|---|---|
| `flash-sd.sh`: "No removable/external disk detected" | Reseat the card or reader, then `./flash-sd.sh --list`. Try another reader |
| "Multiple removable disks detected" | Give the disk: `./flash-sd.sh /dev/diskN` |
| "is not external/removable" | It is probably not the card. Do not use `--force` unless you are sure |
| "No image found" | Run `./build.sh`, or set `IMAGE=...` |
| "The card does not match the image" | Do not use the card. Retry, or another card or reader |
| Pi shows no activity, no network | Reflash; try another card; check the power supply |
| `ssh: connect ... Connection refused` | It is not the Pi, or it is still booting. Check the MAC in `arp -a` |
| `Permission denied` for root | The image is not a development image; see `debug-tweaks` in `softphone-image.bb` |
| Rainbow square or throttling | The power supply is too weak |
