# Pi 3B hardware: order of work

Status: **a plan, nothing here is built or tried except step 1's software.** Facts about parts and
Linux audio are from general knowledge and must be checked on the device before relying on them.
It narrows [hardware-options.md](hardware-options.md) to the parts in hand (2026-12-08).

## Parts in hand

| Part | Use | Model |
|---|---|---|
| Raspberry Pi 3B | the phone | |
| Adafruit 128x64 OLED Bonnet (3531) | small screen, joystick, buttons A and B | task 9 in [WEB-UI.md](../softphone/WEB-UI.md) |
| USB headset | microphone and speaker today | |
| Rotary encoder / wheel | choose the peer | **to be told** (bare encoder with push switch, or a USB knob?) |
| Battery or UPS board | run without mains | **to be told** (the model decides the software) |
| Microphone and speaker (not USB) | audio on the board | **to be told** (I2S codec board, or an I2S mic plus an amplifier?) |
| Larger screen (HDMI or DSI) | a browser on the Pi, task 6 | **to be told** |
| Bluetooth headphones | wireless audio, wanted if possible | the Pi 3B has Bluetooth 4.1 on board |

## Order of work, one at a time

1. **OLED bonnet and USB headset** (**partly done, 2026-12-09:** the screen works and buttons A and B place
   and cancel a call; the joystick pins and the headset audio are still to be checked. Results in
   [modules/oled/README.md](../modules/oled/README.md), "Tried on the Pi"). Build and flash
   the image, then: `cat /proc/asound/cards` lists `USB-Audio` as card 0; the page opens; the bonnet shows
   `3c` in `i2cdetect -y 1`; check the button pins and the screen's orientation; a call both ways with the
   Cisco phone. *Done when:* a call is placed and answered with the bonnet and heard both ways.
2. **Bluetooth headset.** See below. Needs step 1's audio to work first, so that a fault can be told from
   a Bluetooth fault.
3. **Wheel.** A rotary encoder on GPIO can be given to the kernel with a device-tree overlay
   (`rotary-encoder`), so it appears as an input device that `oled-ui` and the page can read; a USB knob
   already does. Pins must avoid the bonnet's (I2C 2 and 3, and the button lines 4, 5, 6, 17, 22, 23, 27
   as far as I remember; check). *Done when:* turning the wheel moves the choice on the screen and
   pressing it calls.
4. **Battery.** The board decides the software: a fuel gauge or voltage monitor on I2C or a UART, a way to
   show the level on the OLED, and a **clean shutdown before the battery dies** so the card is not
   corrupted (the Pi 3B has no sleep mode). Measure the draw first. *Done when:* a battery level is
   shown, and a low battery shuts the Pi down by itself.
5. **Microphone and speaker on the board.** An I2S codec or mic plus amplifier needs a device-tree overlay
   and an ALSA card; the softphone then uses it as `AUDIO_DEVICE`. **Echo** (a speaker and a microphone
   close together, speakerphone) is a separate and larger piece of work. *Done when:* a call is heard
   both ways with no USB headset, and echo is measured.
6. **A larger screen.** Task 6 in WEB-UI.md (a browser on the Pi): measure memory and start-up on
   the 3B before committing.

## Bluetooth headphones (step 2)

What is likely true, to be checked:

- The Pi 3B has Bluetooth on its Wi-Fi chip. Wi-Fi and Bluetooth share the 2.4 GHz band and the chip,
  so audio dropouts are possible while Wi-Fi is busy. The wired Ethernet is a way to tell them apart.
- **Headphones with a microphone have two profiles.** *A2DP* is good stereo sound **to the headphones
  only** (no microphone). *HFP/HSP* carries the microphone and the sound, but narrowband (8 kHz,
  or 16 kHz with the mSBC codec). A phone call needs HFP/HSP, so the call sounds like a phone call, not
  like music. Pure headphones with no microphone cannot be used for a call, only to listen.
- Our SIP client already sends and receives narrowband G.711 over ALSA (`AUDIO_DEVICE`), so HFP's
  quality is no worse than the call itself.
- The software needs a Bluetooth stack (BlueZ) and an audio layer that makes the headset an ALSA or
  PipeWire device. Which one is available in the Yocto release (bluez-alsa, PipeWire with WirePlumber) is
  **not checked**. The audio layer decides how the client opens the device.
- **Pairing needs a user interface**: scan, choose, pair, remember. The page (and later the OLED) can
  hold it, as the Wi-Fi screen does. The paired device is saved and reconnected at boot.
- When the headset is not connected, the call must fall back to the USB headset or the board audio, and
  say so.

Open questions for step 2: which headphones (a model with a microphone and HFP), whether the call
quality of HFP on the Pi is acceptable (it is the usual weak point), and how pairing is shown.

## What I need from you

For steps 3 to 6 the exact models of the wheel, the battery or UPS board, the audio board and the
display, so that the pins, the overlays and the power measurements are right. Until then step 1 is
the only one with software to write.
