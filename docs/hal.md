# Hardware abstraction layer (HAL)

Status: **draft. A proposal; only the audio and Wi-Fi rows exist in code.**
Background: [hardware options](hardware-options.md), [yocto/SPEC.md](../yocto/SPEC.md).

## Goal

The softphone code does not change when the hardware does. Each kind of hardware
sits behind a small interface that says what the application needs, not how the
hardware does it.

## Rules

1. An interface is stated in what the application needs ("battery percentage and
   whether it is charging"), never in hardware terms.
2. Where it is cheap, the interface is a text protocol over a pipe, like the
   one `wifi-helper` and the SIP client's control mode use. The hardware side is
   then a separate program that can be replaced or tested alone, and Java, Lua
   and C++ can all use it.
3. The implementation is chosen at build time or by a configuration file. Each
   interface has a fake implementation, so everything is testable on a laptop
   and in containers.
4. No hardware names in application code. If a hardware change forces an edit
   outside the HAL, the interface was wrong: fix the interface.

## Interfaces

| Area | The application needs | Exists today | Pi 3B | Possible ESP32 |
|---|---|---|---|---|
| Audio | Capture and play 16-bit mono at the call's rate | `modules/sip/audio` (`audio_device.h`, miniaudio) | ALSA, USB sound card | I2S codec |
| Wi-Fi | Scan, connect, status, saved network | `modules/wifi` (`wifi-helper`, wpa_supplicant) | wpa_supplicant | ESP-IDF Wi-Fi |
| Input | Roll up, roll down, press | UI accepts arrow keys or scroll, and Enter | Linux input events | GPIO driver |
| Power | Battery percentage, charging yes/no, request shutdown | No | None, or a UPS board | Fuel gauge |
| Device identity | A unique, stable ID | No | CPU serial | Chip ID |
| Location, time | Position and a clock source | No | GPS over USB (GT-U7) | GPS over UART |
| Ringer and indicators | Ring, stop, show status | No | To decide | To decide |
| Display | Draw the UI | The UI toolkit | HDMI or DSI | LCD driver |

## The screen as a web page

A possible common layer: the UI is an HTML page talking to a small web server
with three endpoints (`/events`, `/command`, `/peers`), so the same page can run
on any board that has a browser. The server's back end differs: on Linux boards
it is [`web-bridge`](../modules/web/README.md), which connects to the SIP client
through pipes. An ESP32 (ESP-IDF on FreeRTOS, not Linux) would serve the same page
with `esp_http_server`, and the pipes would be queues between tasks, with the same
text lines. The SIP stack there is a rewrite in any case.

## Limits

- **Above the HAL** (SIP signalling, control protocol, peer list, UI screens)
  should carry over to any Linux board.
- **An ESP32 is a rewrite**: no Linux, Java or Sofia-SIP. The HAL cannot make
  that free. At best the interfaces and the server stay the same, with separate
  firmware behind them.
- Display toolkit and memory limits cannot be hidden by a HAL.

## Next steps

1. After the first Pi boot, add the **input** interface (the wheel is central),
   then **power**.
2. Decide how the UI receives hardware events: the same pipe style as the SIP
   client, or the existing keyboard events.
3. Add a fake implementation with each new interface.
