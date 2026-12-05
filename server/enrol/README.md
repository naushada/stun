# Device enrolment, server side

Design: [softphone/ENROLLMENT.md](../../softphone/ENROLLMENT.md).

Built so far: `devices.py`, the admin tool for device records, and `enrol.py`,
the enrolment logic. **There is no web endpoint yet**, so a printed code cannot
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

Test: `podman build server/enrol`
