# oled-ui

Shows the softphone on a 128x64 SSD1306 OLED and takes the buttons of the Adafruit OLED
bonnet. Task 9 of [softphone/WEB-UI.md](../../softphone/WEB-UI.md). It is a client of
`web-bridge` on the same machine, like the web page: it reads `GET /events` (the events),
`GET /peers` (the list) and sends `POST /command`. The SIP client and the bridge are not changed.

**Status:** the program is built and tested in the container (unit tests, and an end to end test
with a fake bridge and fake buttons), and **has been run on a Pi 3B with the bonnet** (2026-12-09,
see "Tried on the Pi" below). The screen, A and B work; the joystick's pins are still to be found.

## Screens and buttons

| Screen | Shown | Buttons |
|---|---|---|
| Connecting | the bridge is not there yet (retried every 2 s) | |
| Set up | Wi-Fi to choose, activation needed, login needed, cannot register: "Open the page on the device" | |
| Ready | the list of phones, five rows, the chosen one lit; the last row says `Up/Down  A: call` | Up, Down choose; Select or A call |
| Calling, Ringing | the name of the phone | B or Select cancel |
| Incoming call | the caller's name (double size), else the address | A or Select accept, B decline |
| In a call | the name | B or Select hang up |

After a call the Ready screen shows "Ended: <reason>". A press of Select, A or B within one second
of the last one, or of an incoming call, is ignored for calling, answering and hanging up (a press
already on its way must not take a call). Moving in the list is never held back. Names are text:
anything but printable ASCII is shown as `?`.

Wi-Fi, the activation code and the login need a keyboard: they are done on the web page once
([ONBOARDING.md](../../softphone/ONBOARDING.md)).

## Options

```
oled-ui [-p port] [-i i2c-device] [-a address] [-F] [-c gpiochip] [-g u,d,s,a,b] [-f file] [-k path]
```

| Option | Meaning |
|---|---|
| `-p` | the bridge's port on this machine (default 8080). `WEB_BRIDGE_TOKEN`, if set, is sent as `X-Token` |
| `-i`, `-a` | the screen: I2C device (`/dev/i2c-1`) and address (`0x3c`) |
| `-F` | turn the picture upside down |
| `-c`, `-g` | the buttons: GPIO chip (`/dev/gpiochip0`) and the five line numbers for Up, Down, Select, A, B |
| `-f FILE` | write each frame to a file instead of the screen: ASCII art if it ends in `.txt`, else a PNG |
| `-k PATH` | read the buttons as letters `u d s a b` from a FIFO or file instead of the GPIO lines |

`-f` and `-k` need no hardware: they are how the tests run.

**Seen on the board (photo, 2026-12-08):** the buttons are printed `#5` and `#6` and the screen is printed
"1.3" OLED 128x64". So A is GPIO 5 and B is GPIO 6, as in the default. The joystick lines are still
unchecked. A 1.3" panel can be an SH1106 instead of an SSD1306; this program drives an SSD1306. If the
picture is shifted by two columns or garbled, that is the cause, and the fix is in `output.cpp`.

**Pin numbers.** The defaults `-g 17,22,4,5,6` (Up, Down, Select, A, B) are from memory of Adafruit's
example for this bonnet and are **not checked**. Select may share a pin with the screen's reset
line on some revisions. Check Adafruit's guide for product 3531 and the board, and fix the default
(or the service's options) before relying on them. The program does not use the reset line.

## At boot

`softphone-oled.service` (after `softphone.service`) runs `/usr/libexec/softphone-oled-run`, which starts
`oled-ui` only when `SOFTPHONE_OLED=1` in `/etc/softphone/softphone.env` (default 0: a device without the
bonnet does nothing, quietly) and the mode is `web`. Settings in the same file: `OLED_FLIP=1`,
`OLED_I2C_ADDRESS`, `OLED_I2C_DEVICE`, `OLED_GPIO_CHIP`, `OLED_GPIO_LINES` (Up,Down,Select,A,B); the port is
`SOFTPHONE_WEB_PORT`. `SOFTPHONE_OLED=1` also makes an incoming call ring instead of being answered at once.
If the screen does not answer (no bonnet, no I2C), the program exits and systemd tries again every 15 s;
see `journalctl -u softphone-oled`. The script is tested by `scripts/test-softphone-run.sh`; the service
itself is not tried on a Pi.

To use the bonnet: `SOFTPHONE_OLED=1` in `softphone.env`, then `systemctl restart softphone softphone-oled`.

## Tried on the Pi

Pi 3B, image built on 2026-12-09, the bonnet on the 40-pin header (joystick end over the SD card end).

| Check | Result |
|---|---|
| `/dev/i2c-1` after boot | **missing** in the first image: the bus was on (`dtparam=i2c_arm=on`) but the `i2c-dev` module was not loaded. `modprobe i2c-dev` made it appear. Fixed in the recipe (`/etc/modules-load.d/softphone-i2c.conf`), not yet seen in a fresh image |
| `i2cdetect -y 1` | the screen answers at `3c` |
| Panel type | an **SSD1306**: the text is sharp, not shifted, no noise at the edge. No SH1106 support is needed |
| Orientation | upright with the joystick on the left and A, B on the right, with no `OLED_FLIP` |
| Service | `softphone-oled` connects to the bridge ("connected to the bridge on port 8080"). It restarts every 15 s until `/dev/i2c-1` exists, so the missing node did no harm beyond a delay |
| Screens seen | "Set up" (Wi-Fi screen waiting), then "Ready" with the list |
| Button A (GPIO 5) | placed a call to the chosen phone |
| Button B (GPIO 6) | cancelled it |
| Joystick Up, Down, Select (17, 22, 4) | **not confirmed**. Down showed nothing because the list held one phone. Select did nothing for the person trying it. Find the real pins with `gpiomon` (below) |

Find the joystick's pins: stop the service (it holds the lines), watch the candidates, press each direction,
and start the service again:

```sh
systemctl stop softphone-oled
gpiomon -c gpiochip0 -e falling -b pull-up 4 5 6 17 22 23 27     # libgpiod 2.x: options before the lines
systemctl start softphone-oled
```

Then set the numbers in `/etc/softphone/softphone.env` as `OLED_GPIO_LINES=up,down,select,a,b` (for example
`OLED_GPIO_LINES=17,22,4,5,6`) and restart `softphone-oled`, so that no rebuild is needed to try them. Once
they are known, change the default in `softphone-oled-run` and `main.cpp`.

Other things met on the way:
- A **5 W phone charger** gave one `undervoltage` event at boot. The Pi 3B needs 5 V 2.5 A.
- The Wi-Fi screen can be skipped on the bonnet (**A** while the list waits, which posts `choose skip` to the bridge's `/wifi`), but a network cannot be chosen or a password typed there. While the device connects, the screen says so. Not yet tried on the Pi. Before that, it could not be answered at all: with no Ethernet and no `--wifi-ssid` at flash time, a
  new device cannot be set up. `flash-sd.sh` puts the password in with `--wifi-psk-file FILE`;
  `WIFI_PSK=... sudo ./flash-sd.sh` does **not** work, because `sudo` drops the variable and the script asks.

## Looking at the screens without the bonnet

```sh
oled-preview DIR        # one PNG for every screen
```

## Tests

`oled-frame-test` (the font, drawing, the SSD1306 memory layout, the PNG), `oled-view-test` (the
screens and the buttons, with the clock passed in), and `test/oled_ui_test.py` (the program against a
fake bridge: calls, answering, declining, the guard, a lost and a returning bridge, SIGTERM).
Run them in the container (`ctest -R oled`).
