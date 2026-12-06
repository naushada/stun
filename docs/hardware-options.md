# Hardware options for the softphone

Status: **exploration only.** Nothing here has been bought, built or measured.
Parts, runtimes and ESP32 points are from general knowledge: check them before
relying on them.

## Order of work

1. Verify audio on the Raspberry Pi 3B ([rpi-verification](rpi-verification.md)).
2. Run a short ESP32-S3 trial: register with our server, make one call with
   clear two-way audio.
3. Choose the product board from the measurements (power, CPU and memory,
   sound quality, echo).

Open: a desk or carry-around device with hours of battery, or a pocket phone?

## Raspberry Pi 3B parts

- **Wheel:** first a USB knob sending Up, Down and Enter; later a rotary encoder
  with push switch on GPIO (see [yocto/SPEC.md §7](../yocto/SPEC.md)).
- **Screen:** the UI is 480×360. Recommended: DSI or HDMI, 3.5–4.3", 800×480.
  SPI panels are smaller but slow, use GPIO pins, are uncertain with JavaFX and
  need UI changes.
- **Battery:** a Pi UPS board, or Li-ion cell, charger, protection and 5 V boost
  of at least 2.5 A, able to run while charging and report the level. About
  4–6 hours from 5000 mAh at 2.5–3.5 W. The Pi 3B has no sleep mode.

## ESP32-S3 (second product, not a port)

The Yocto image, Java UI and Sofia-SIP client do not carry over. The server side
(Kamailio, rtpengine, peer list) should.

Needs an ESP32-S3 with PSRAM, plus: codec (ES8311) or I2S microphone (INMP441)
and amplifier (MAX98357A), speaker, 2.4–2.8" SPI LCD, rotary encoder and keys,
Li-ion cell with charger, regulator and fuel gauge.

For: size, cost, boot time, much longer battery life. Against: new firmware,
video very limited, cellular harder. Main risks: SIP stack (including TLS and
compatibility with our server) and echo cancellation; licences unchecked.

### Board on hand: ESP32-WROOM-32 (one)

The original ESP32; this module has no PSRAM and about 520 KB of internal RAM.
Usable for learning: Wi-Fi, SIP registration, I2S microphone and amplifier,
perhaps a basic call with a headset. TLS, SIP and audio together will be tight,
and echo cancellation is not expected to fit. **Do not judge the ESP32 product
option by it:** use an ESP32-S3 with PSRAM for that.

## GPS module on hand: GT-U7

A u-blox NEO-6M style module (from general knowledge, not tried): NMEA over a
3.3 V serial line, 9600 baud by default, with its own USB socket and a PPS pin.

- **Pi 3B:** try it over USB first. On the GPIO serial pins it would clash with
  the serial console that the image enables.
- **ESP32-WROOM-32:** use a spare hardware UART.
- Needs a view of the sky; the first fix can take minutes, longer or never
  indoors.
- Possible uses: location, and a time source without a network (`gpsd` with
  chrony). No software for either exists here, and what the softphone should do
  with a location is undecided.

## 555 timer module on hand

Not needed by the design: the Pi and ESP32 do timing, blinking and debouncing in
software. Possible bench uses: blinking an LED or sounding a buzzer without
software, or a test pulse source. A 555 output driven from 5 V must not be wired
straight to a 3.3 V input pin.

## Not yet covered

| Item | Note |
|---|---|
| Speaker and microphone | The Pi has no microphone input |
| Echo cancellation | Needed for speakerphone |
| Ringer | Check what the software does for an incoming call |
| Buttons | Answer, hang up, volume, power |
| Safe shutdown | Low battery must not cut power and corrupt the card |
| Clock | No battery-backed clock; TLS needs the right time |
| Cellular | Wi-Fi only so far; the iot repository has WP7702 work |
| Indicators | Battery, signal, registration, missed calls |
| Enclosure | Heat and Wi-Fi antenna |
| Video later | Affects screen and board |
