# Onboarding a new device

How a new Raspberry Pi goes from an SD card to a phone that is registered and can
call, using the web page. The design behind it is [ENROLLMENT.md](ENROLLMENT.md);
the page is [WEB-UI.md](WEB-UI.md); building and flashing is
[../yocto/README.md](../yocto/README.md).

Words used below: **`<pi-address>`** is the address of the Pi on your network;
**`<serial>`** is the Pi's serial number; **`<name>`** is the name other phones see;
**`<server>`** is the host name of the server (VPS) that runs Kamailio and the
enrolment service; **`<server-ip>`** is the domain part of the SIP accounts.

## What you need

- A Raspberry Pi 3B with an SD card (8 GB or more), a 5 V 2.5 A power supply and an
  Ethernet cable.
- A **USB headset or USB sound card**. The Pi's own audio has no microphone input.
- The server set up as in [server/enrol/README.md](../server/enrol/README.md) and
  [server/peerlist/README.md](../server/peerlist/README.md): the enrolment service is
  active, and the web server passes `/enrol`, `/confirm` and the peer list to it.
- A Mac (or any machine on the same network) to flash the card and open the page.

## 1. Flash the card

Build and flash the image: [../yocto/README.md](../yocto/README.md), sections 1 to 3.
Put the card in the Pi, plug in the cable and then the power. Wait about a minute.

Find the Pi's address (your router's client list, or `ping raspberrypi.local`), and
log in. The development image has an empty root password:

```sh
ssh root@<pi-address>
```

After a reflash, SSH may refuse with `REMOTE HOST IDENTIFICATION HAS CHANGED`. That
is expected for the same address; run `ssh-keygen -R <pi-address>` and try again.

## 2. Read the serial number (on the Pi)

```sh
tr -d '\0' < /proc/device-tree/serial-number; echo
```

It is 16 characters of `0-9` and `a-f`, such as `00000000xxxxxxxx`. It is built
into the board: it does not change when you reflash, and each Pi has its own.

## 3. Add the device on the server (admin)

On the server, as in [server/enrol/README.md](../server/enrol/README.md):

```sh
export ENROL_SIP_DOMAIN=<server-ip>
sudo -E /usr/local/lib/softphone-enrol/devices.py add <serial> "<name>"
```

It prints the **activation code once**: 10 lowercase letters. Copy it now; only a
hash of it is kept, and it works once. Nothing else is created yet: the SIP account
and its password are made when the Pi uses the code (section 7).

Other admin commands: `list`, `rename`, `revoke` (lost or stolen) and `reopen` (a
new code for a device that is reset or reflashed). They take the serial.

## 4. Turn on the web page (on the Pi)

The web page is the default in an image built after 2026-12-08. Check:

```sh
grep -E '^SOFTPHONE_(ACTION|ENROL)' /etc/softphone/softphone.env     # web, and the server's address
```

An **older image** starts in `serve` mode; set the page by hand. Keep a copy first:

```sh
cp -p /etc/softphone/softphone.env /etc/softphone/softphone.env.orig
sed -i 's/^SOFTPHONE_ACTION=serve/SOFTPHONE_ACTION=web/' /etc/softphone/softphone.env
echo 'SOFTPHONE_ENROL=https://<server>' >> /etc/softphone/softphone.env
systemctl restart softphone
journalctl -u softphone -n 5 --no-pager      # "serving the softphone page on 127.0.0.1:8080"
```

An incoming call shows on the page with **Accept** and **Decline** (Enter and Escape). With
no display connected to the Pi it is **answered at once** instead, because nobody is there to
press Accept. Set `SOFTPHONE_AUTOANSWER=0` or `1` in `softphone.env` to choose, then restart.
To go back to the old behaviour (answer everything, no page): `SOFTPHONE_ACTION=serve`.

## 5. Open the page from your Mac, over SSH

The page listens on `127.0.0.1:8080` **on the Pi** only, so nobody else on the network
can reach it. To see it on your Mac, forward a Mac port to it through SSH.

**Example.** Run this on the Mac and leave it open:

```sh
ssh -L 8080:localhost:8080 root@<pi-address>
```

Then open **http://localhost:8080/** in the Mac's browser. `localhost` there is the
Mac; SSH carries the traffic to port 8080 on the Pi. Closing the SSH session closes the
tunnel, and the page stops updating until you reconnect and reload it.

Variations:

```sh
ssh -L 9090:localhost:8080 root@<pi-address>        # the Mac's port 9090 instead (if 8080 is busy)
ssh -N -f -L 8080:localhost:8080 root@<pi-address>   # no shell, in the background
lsof -nP -iTCP:8080 -sTCP:LISTEN                    # find a background tunnel: the PID is in the 2nd column
kill <pid>                                           # stop it (make sure the line says "ssh")
```

- `bind [127.0.0.1]:8080: Address already in use` means something on the Mac already uses
  that port: pick another, such as 9090.
- If the page opens but stays on "connecting", reload it. The page's event stream
  needs the tunnel to stay up.
- To check the page without a browser, on the Pi: `curl -s -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8080/`
  prints `200`.

**Without a tunnel.** Set `SOFTPHONE_WEB_ADDRESS=0.0.0.0` in `softphone.env` and
restart. A token is then made at the first start in `/var/lib/softphone/web-token`.
Open `http://<pi-address>:8080/#token=<the token>`. The page is then open to the whole
network (plain HTTP, no TLS), guarded only by that token. Use the tunnel unless you need this.

## 6. Wi-Fi (on the page)

A new device shows the **Wi-Fi screen** first and hides everything else until it is done.

- On Ethernet, choose **Skip Wi-Fi**.
- For Wi-Fi, choose the network, then type its password. WPA2 and WPA3 personal and open
  2.4 GHz networks work; hidden and enterprise networks do not yet.
- The network is saved (`/var/lib/softphone/wifi.lua`, root only). Later power-ons use it
  by themselves, with a countdown on the list if you want another.

The password goes from the page to the Pi's Wi-Fi helper and nowhere else. It is not logged.

## 7. Enter the activation code (on the page)

The page shows **"Activation needed"**. Type the code from section 3 and press
**Activate**. Behind the scenes:

1. The Pi sends its serial and the code to `https://<server>/enrol` over HTTPS.
2. The server checks the code against its stored hash. A wrong code is refused.
3. The server makes a **random SIP password and a random list password**, creates the SIP
   account (the serial is its user name) and sends both back. Nobody types or sees them.
4. The Pi saves them in `/var/lib/softphone/account.lua` (root only) and registers.
5. The Pi tells the server it has them (`/confirm`) and the code stops working.

The page then shows **Ready** and the list of other phones. If something goes wrong it says
what: "Code not accepted", "The server asks to wait" (too many tries), or "Trying again:
cannot reach the server".

## 8. Make a call

Plug in the USB headset, choose a name on the list and press **Call**. You should hear the
other side, and they should hear you. **Disconnect** ends the call, and the page goes back to
**Ready** when it ends. If the other side hangs up and the hang-up never arrives, the call is
ended by itself after 30 s without audio.

**Check the sound card first.** On the Pi:

```sh
cat /proc/asound/cards
```

It must list the USB headset as card 0 (`USB-Audio - ...`). Without a USB headset it lists
nothing: the Pi's own audio is not loaded, because it has no microphone input.

An image built **before the sound card order was fixed** (2026-12-08) lists only
`bcm2835 Headphones`. The headset did not start, so a call connects with no sound either
way. Rebuild and reflash. Until then, end any call, then:

```sh
systemctl stop softphone
modprobe -r snd_bcm2835
echo <usb-device>:1.0 > /sys/bus/usb/drivers/snd-usb-audio/bind    # for example 1-1.4:1.0
cat /proc/asound/cards                                              # the headset is now card 0
systemctl start softphone
```

`<usb-device>` is shown by `dmesg | grep snd-usb-audio` (the number before `:1.0`). This lasts
until a reboot.

## 9. Check it on the Pi

```sh
journalctl -u softphone -n 30 --no-pager     # the page, the Wi-Fi, "activation code given", "peer list: ok"
grep sip-client /var/log/messages | tail     # the SIP client: registration, "media negotiated", "media stopped"
ls -l /var/lib/softphone                     # account.lua and wifi.lua, readable by root only
```

Codes and passwords are never written to a log. `media stopped: ... sent=N received=M`
tells you whether audio flowed both ways: `received=0` means nothing came from the other side.

## When something goes wrong

| What you see | What to do |
|---|---|
| The page does not open | Is the tunnel up (section 5)? On the Pi: `systemctl is-active softphone` and the `curl` check above |
| "Code not accepted" | Wrong, used or expired code, or the wrong serial. On the server: `devices.py list`, then `reopen <serial>` for a new code |
| "The server asks to wait" | Too many tries (5 wrong codes for one serial). Wait the time it says |
| "Trying again: cannot reach the server" | The Pi has no network or time yet, or `SOFTPHONE_ENROL` is wrong. The page retries by itself, 5 s then longer |
| Wi-Fi list is empty or the join fails | Check 2.4 GHz and the password; choose **Scan again** |
| "Ready" but no list of phones | The list is fetched from the server with the device's own login: see "peer list" in `journalctl` (`refused`, `unreachable`) |
| Call connects, no sound | Section 8: the USB headset must be card 0 |
| Page stays "In a call" after the other side hung up | Press **Disconnect**. The client also ends the call after 30 s without audio |
| Reflashed the card | The Pi keeps its serial but lost its saved login. Either put the login back (see "Keeping the login across a reflash" below), or on the server `devices.py reopen <serial>` and then section 7 again |
| Device lost or stolen | On the server `devices.py revoke <serial>`; its SIP password stops working |

## Keeping the login across a reflash

Before you reflash a device that is already activated, save its login, and put it on the new card. It then
registers by itself after the first boot, with no activation code (section 7 is skipped):

```sh
cd yocto
./pull-account.sh <pi-address> ~/softphone-<name>.lua       # outside the repository; it holds passwords
./flash-sd.sh --account ~/softphone-<name>.lua /dev/diskN
```

Do **not** run `devices.py reopen` for the device: that removes its SIP account on the server and the saved
login stops working. Details: [../yocto/README.md](../yocto/README.md), section 3.

## Short version

1. Flash, boot, find `<pi-address>`, read `<serial>`.
2. Server: `devices.py add <serial> "<name>"`, copy the code.
3. Pi: `SOFTPHONE_ACTION=web`, `SOFTPHONE_ENROL=https://<server>`, restart.
4. Mac: `ssh -L 8080:localhost:8080 root@<pi-address>`, open http://localhost:8080/.
5. Page: Wi-Fi (or Skip), the code, Activate, then Call.
