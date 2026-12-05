# Device enrolment, server side

Design: [softphone/ENROLLMENT.md](../../softphone/ENROLLMENT.md).

Built so far: `devices.py`, the admin tool for device records, `enrol.py`,
the enrolment logic, and `service.py`, which serves it on a local socket (see
below). **The web server does not forward to it yet**, so a printed code cannot
be used. Neither has run on a server. `kamctl` receives each new password as an
argument, so other users of the server could see it in the process list.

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

## The service

`service.py --domain VPS_IP` listens on `/run/softphone-enrol/enrol.sock`. The
web server passes the device's address in `X-Client-Address`.

| Request | Body | `200` reply |
|---|---|---|
| `POST /enrol` | `{"serial": "...", "code": "..."}` | `{"name", "sip_username", "sip_password"}` |
| `POST /confirm` | `{"serial": "...", "sip_password": "..."}` | `{}` |

| Status | Meaning for the device |
|---|---|
| `403` | Refused: wrong, used or expired code, or unknown serial |
| `429` | Wait `Retry-After` seconds: over 30 requests a minute, or 5 refusals for one serial |
| `503` | Try again later |
| `400`, `404` | Faulty request |

Test: `podman build server/enrol`
