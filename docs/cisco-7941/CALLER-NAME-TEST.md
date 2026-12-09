# Test plan: the caller's name on the Cisco 7941

Goal: a call from an enrolled Pi named "Kitchen" shows **Kitchen** on the Cisco
7941, not the serial number.

How the name travels: the softphone's client puts it in the display-name part of
the `From` header (`"Kitchen" <sip:SERIAL@SIP_NAME>`), see
[softphone/SPEC.md](../../softphone/SPEC.md). Kamailio passes `From` on
unchanged. The name is not stored in Kamailio: the `subscriber` table has no name
column, so `kamctl add` cannot take one. An enrolled device gets its name from
`devices.py add SERIAL "Kitchen"`; a hand-made account has a name only when
`display_name` is set in its Lua config (`SIP_DISPLAY_NAME` in `~/.sip/alice.env` for
`launch.sh alice`, or in `/etc/softphone/softphone.env` on a Pi).

Status: **not yet run on a phone.** The client side has unit tests only. Fill in
the Result column below when you run it.

## Before you start

1. The Pi runs a build that includes the caller-name change (commit `7c5510c`).
   For a hand-made account, also the `display_name` key (see
   [configuration.md](../configuration.md)).
2. The Pi is enrolled: `devices.py list` shows it `active` with its name.
3. The name is on the Pi (this does not print the passwords):
   `grep '^ *name' /var/lib/softphone/account.lua`.
4. The Cisco phone is registered over TCP: `sudo kamctl ul show` lists it.

## Run

5. On the VPS, capture the signalling:
   `sudo tcpdump -ni any -s0 -w /tmp/name.pcap 'port 5080'`
6. Call the Cisco phone's user from the Pi (the web page's call button, or the
   OLED's A button).
7. Look at the Cisco screen and write down what it shows.
8. Read the capture:
   `tcpdump -nr /tmp/name.pcap -A | grep -aE '^(INVITE|From:)'`
9. Read the phone's own log:
   `curl -s http://PHONE_IP/FS/cache/log88 | grep SIP_MSG`

## Checks

| # | Check | Expected | Result |
|---|---|---|---|
| 1 | INVITE from the Pi (capture) | `From: "Kitchen" <sip:SERIAL@SIP_NAME>` | |
| 2 | INVITE forwarded to the Cisco over TCP | the same `From`, unchanged | |
| 3 | Cisco screen | `Kitchen` | |
| 4 | The call still gets `407`, then `200` | the display name does not break the login rule | |

## Variants

| Variant | Expected | Result |
|---|---|---|
| Hand-made account, no `display_name` | the phone shows the user part; `From` is plain | |
| Hand-made account with `display_name = "Front desk"` | `From: "Front desk" <sip:…>`; the phone shows it | |
| Name with a space, an accent, a quote, or over 32 characters | the quote is dropped, the name is cut at 32; write down what the phone shows for the accent | |
| Cisco calls the Pi | the Pi's page or OLED shows the phone's `<displayName>` (`INCOMING <uri> <name>`) | |
| After `devices.py rename SERIAL "New"` | a call shows the old or the new name: not known, record it (the name is saved on the device when it enrols, so expect the old one until it enrols again) | |

## If the header is on the wire but the phone does not show it

That is a phone setting, not the client. Kamailio adds no `Remote-Party-ID`, so
the phone should use `From`. Compare the phone's `<displayName>` handling in
[BRINGUP.md](BRINGUP.md) section 6.

## Do not put in the results

The Pi's address, the serial, the phone's address or any password: use the
placeholders above.
