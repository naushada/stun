# Device enrolment, server side

Design: [softphone/ENROLLMENT.md](../../softphone/ENROLLMENT.md).

Built so far: `devices.py`, the admin tool for device records, `enrol.py`,
the enrolment logic, `service.py`, which serves it on a local socket, and the
web server rules that forward to it. Status: installed once on an Ubuntu 24.04
VPS (Python 3.12, MySQL), where a test device enrolled with a real `kamctl` and
was revoked. The softphone app has only enrolled against a local copy; no real
device has used the server. `kamctl` receives each new password as an argument,
so other users of the server could see it in the process list.

```bash
export ENROL_SIP_DOMAIN=VPS_IP               # needed to remove accounts
sudo -E ./devices.py add 00000000a1b2c3d4 "Kitchen"   # prints the code once
sudo -E ./devices.py list
sudo -E ./devices.py rename 00000000a1b2c3d4 "Front desk"
sudo -E ./devices.py revoke 00000000a1b2c3d4  # lost or stolen
sudo -E ./devices.py reopen 00000000a1b2c3d4  # recovered or reset: new code
```

- Records are in `/var/lib/softphone-enrol/devices.lua`, readable by root only.
  Only a hash of each code is kept: a lost code is replaced with `reopen`.
- Read a Pi's serial on the Pi:
  `tr -d '\0' < /proc/device-tree/serial-number; echo`

## Install on the VPS

After [the peer list](../peerlist/README.md) is installed. This opens an
account-creating service to the internet: read the design's security rules
first. Copy `server/enrol` and `server/peerlist` to the VPS, then:

```bash
cd ~/enrol
sudo install -d /usr/local/lib/softphone-enrol
sudo install -m 755 devices.py enrol.py service.py /usr/local/lib/softphone-enrol/
sudo install -m 644 softphone-enrol.service /etc/systemd/system/
echo 'ENROL_SIP_DOMAIN=VPS_IP' | sudo tee /etc/softphone-enrol.env
sudo systemctl daemon-reload
sudo systemctl enable --now softphone-enrol
systemctl is-active softphone-enrol                    # active

cd ~/peerlist        # with the new files; .env stays
sudo install -m 755 peerlist.py /usr/local/lib/softphone-peers/peerlist.py
sudo docker compose up -d --force-recreate
```

`VPS_IP` is the domain part of the accounts, as in `kamctl add user@VPS_IP`.

Admin commands then are:

```bash
sudo ENROL_SIP_DOMAIN=VPS_IP /usr/local/lib/softphone-enrol/devices.py list
```

### Check it

Add a test device, enrol it from your own machine, then revoke it:

```bash
sudo ENROL_SIP_DOMAIN=VPS_IP /usr/local/lib/softphone-enrol/devices.py add 0000000000000001 Test
# elsewhere, with the printed code; the reply holds a password: do not share it
curl -i https://yourname.duckdns.org/enrol -d '{"serial":"0000000000000001","code":"CODE"}'
sudo journalctl -u softphone-enrol -n 5
sudo ENROL_SIP_DOMAIN=VPS_IP /usr/local/lib/softphone-enrol/devices.py revoke 0000000000000001
```

The log must show **your machine's public address**. If it shows a `172.`
address, every caller shares one limit: do not leave it running like that.

To close enrolment: `sudo systemctl disable --now softphone-enrol` (the web
server then answers `502`, and the peer list keeps working).

## The service

`service.py --domain VPS_IP` listens on `/run/softphone-enrol/enrol.sock`. The
web server passes the device's address in `X-Client-Address`.

| Request | Body | `200` reply |
|---|---|---|
| `POST /enrol` | `{"serial": "...", "code": "..."}` | `{"name", "sip_username", "sip_password", "list_user", "list_password"}` |
| `POST /confirm` | `{"serial": "...", "sip_password": "..."}` | `{}` |

The web server also asks it `GET /auth/list` to check a device's login for
`https://.../device/peers.txt`; that request is not reachable from outside.
Install the new `peerlist.py` too, so that the list shows device names.

| Status | Meaning for the device |
|---|---|
| `403` | Refused: wrong, used or expired code, or unknown serial |
| `429` | Wait `Retry-After` seconds: over 30 requests a minute, or 5 refusals for one serial |
| `503` | Try again later |
| `400`, `404` | Faulty request |

Tests: `podman build server/enrol`, and `server/enrol/test-web.sh`, which runs
the real web server with the service (and a stand-in `kamctl`).
