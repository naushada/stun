# oled-ui

Shows the softphone on a 128x64 SSD1306 OLED and takes the buttons of the Adafruit OLED
bonnet. Task 9 of [softphone/WEB-UI.md](../../softphone/WEB-UI.md). It is a client of
`web-bridge` on the same machine, like the web page: it reads `GET /events` (the events),
`GET /peers` (the list) and sends `POST /command`. The SIP client and the bridge are not changed.

**Status:** the program is built and tested in the container (unit tests, and an end to end test
with a fake bridge and fake buttons). It has **not been run on the bonnet**: the I2C and GPIO
code is not tried, and the default pin numbers are from memory (see below).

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

## Looking at the screens without the bonnet

```sh
oled-preview DIR        # one PNG for every screen
```

## Tests

`oled-frame-test` (the font, drawing, the SSD1306 memory layout, the PNG), `oled-view-test` (the
screens and the buttons, with the clock passed in), and `test/oled_ui_test.py` (the program against a
fake bridge: calls, answering, declining, the guard, a lost and a returning bridge, SIGTERM).
Run them in the container (`ctest -R oled`).
