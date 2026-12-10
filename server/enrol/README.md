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
sudo -E ./devices.py invite "Alice"          # for the phone app: makes the serial too
sudo -E ./devices.py list
sudo -E ./devices.py rename 00000000a1b2c3d4 "Front desk"
sudo -E ./devices.py revoke 00000000a1b2c3d4  # lost or stolen
sudo -E ./devices.py reopen 00000000a1b2c3d4  # recovered or reset: new code
```

- Records are in `/var/lib/softphone-enrol/devices.lua`, readable by root only.
  Only a hash of each code is kept: a lost code is replaced with `reopen`.
- `invite` is for the phone app, which has no serial. It makes an 8-digit hex serial
  (the account's user name) and prints `invite code: SERIAL-CODE`. The app sends
  the two parts to `/enrol` as `serial` and `code`, exactly as a Pi does; revoke
  and reopen take the serial (see `list`). Nothing else on the server changes.
- Read a Pi's serial on the Pi:
  `tr -d '\0' < /proc/device-tree/serial-number; echo`

## Install on the VPS

After [the peer list](../peerlist/README.md) is installed. This opens an
account-creating service to the internet: read the design's security rules
first. Copy `server/enrol` and `server/peerlist` to the VPS, then:

```bash
cd ~/enrol
sudo install -d /usr/local/lib/softphone-enrol
sudo install -m 755 devices.py enrol.py service.py cleanup.py sip_logins.py /usr/local/lib/softphone-enrol/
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

## Clean up: remove all accounts and devices

For a fresh start while testing. `cleanup.py` removes **every Kamailio account of one
domain**, including accounts made by hand such as `alice` and `bob`, their registrations,
and all device records. It never touches another domain.

```bash
export ENROL_SIP_DOMAIN=VPS_IP
sudo -E /usr/local/lib/softphone-enrol/cleanup.py                 # a dry run: only shows the list
sudo -E /usr/local/lib/softphone-enrol/cleanup.py --delete        # you type the domain to confirm
sudo -E /usr/local/lib/softphone-enrol/cleanup.py --delete --yes  # no question (a script)
```

| Option | Meaning |
|---|---|
| `--keep USER` | keep this account, and the device with this serial. Repeat it, or use commas: `--keep alice,bob` |
| `--keep-devices` | keep the device records, as revoked: `devices.py reopen <serial>` then gives a new code |
| `--users-file FILE` | remove the user names in FILE (one per line) instead of asking Kamailio |
| `--backup-dir DIR` | where the backup goes (default `/var/lib/softphone-enrol/backups`) |
| `--file FILE` | the device records (default `/var/lib/softphone-enrol/devices.lua`) |

- **It does nothing without `--delete`**, and then asks you to type the domain. Without a
  terminal, or with a wrong answer, it stops and changes nothing.
- **Before removing anything** it saves a copy of the device records and the list of accounts
  in `backups/cleanup-<time>/` (owner only). Passwords are not saved: a removed account is
  made again with `kamctl add`, or by enrolling the device again.
- It lists the accounts with `kamctl db show subscriber`. If it cannot read that output
  (it says so and stops before removing anything), write the user names in a file and use
  `--users-file`. **Always read the dry run first.** That output was only tried with
  stand-in tables in the tests, not against a real Kamailio.
- If `kamctl` fails for an account, that account's device record is kept and the tool
  exits with an error; run it again.
- After it, a device that was enrolled has no account and a dead code. Add it again
  (`devices.py add <serial> "<name>"`) and enter the new code on its page. The peer list
  refreshes by itself; to refresh it at once: `sudo systemctl start softphone-peers.service`.

## Peer list with the SIP login

A phone (or anyone) can fetch `/device/peers.txt` with HTTP basic login set to **a SIP
account's user name and password**: the same ones it registers with. There is no second
password to type, and revoking an account (or changing its password) closes the list too.
A device's own list login still works, and its SIP login too.

How it works: Caddy's `forward_auth` on `/device/peers.txt` (already in the Caddyfile) asks
`/auth/list`, which checks the login. For a SIP login it compares `md5(user:domain:password)` with
the `ha1` Kamailio keeps for the account, read with `kamctl db show subscriber` (the same
command `cleanup.py` uses) and kept for 30 seconds. Wrong guesses count against the caller's
address as before (5 in a row, then a 15-minute wait for that address and user). If Kamailio
cannot be read the answer is `503`, not a refusal. Passwords are never logged or stored.

Check it on the VPS (this part has been tried only with stand-in tables in the tests):

```bash
sudo kamctl db show subscriber | head -3        # the header must have username, domain and ha1
curl -s -o /dev/null -w '%{http_code}\n' -u alice:RIGHT_PASSWORD https://yourname.duckdns.org/device/peers.txt   # 200
curl -s -o /dev/null -w '%{http_code}\n' -u alice:wrong https://yourname.duckdns.org/device/peers.txt            # 401
sudo journalctl -u softphone-enrol -n 5         # shows refused/unavailable, never a password
```

If `kamctl` does not show an `ha1` column (Kamailio is set to keep plain passwords only),
the service answers `503` and says so in the log.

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
