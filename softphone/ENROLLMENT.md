# Device enrolment

Status: **design approved 2026-12-05. See §11 for what is built.**

## 1. Goal

A buyer takes the device out of the box and uses it with as little input as
possible: no server address, user name or password.

| The buyer does | When |
|---|---|
| Chooses the Wi-Fi network and types its password (nothing with a cable) | First power-on, or a new network |
| Types the activation code from the sticker | First power-on, or after a reset |

After that, powering on is enough.

## 2. Words

| Term | Meaning | Secret? |
|---|---|---|
| Serial number | Built into the Raspberry Pi (`/proc/device-tree/serial-number`); the SIP user name | No |
| Name | Set by the admin ("Kitchen"); what others see on the wheel | No |
| Activation code | Printed on the sticker; used once | Yes |
| SIP password, list password | Made by the server for one device; nobody types or sees them | Yes |

Proposed code: **10 lowercase letters**, without `i`, `l` and `o`, such as
`kmwfzrtqbn`. It needs no change of key set on the wheel, and with the limits
in §6 it cannot practically be guessed.

## 3. Preparing a device (admin)

1. Read its serial number.
2. On the server: add serial and name. The tool prints a new activation code.
3. Print the sticker and ship.

Built into the image, the same for every device: the enrolment and peer list
address (`https://...duckdns.org`) and the SIP server address.

## 4. First power-on

```text
Wi-Fi screen ──▶ wait for network and correct time ──▶ "Enter activation code"
device ──HTTPS POST /enrol {serial, code}──▶ server
server: checks them, makes passwords, creates the SIP account
device ◀── {name, sip_password, list_user, list_password}
device: registers; once registered, saves everything (owner only)
device ──HTTPS POST /confirm {serial, sip_password}──▶ server: the code dies
```

- The Pi has no battery clock: HTTPS fails until the time is set from the
  network, so the device waits for that.
- The reply may be lost (power cut). The same serial and code may be sent
  again until the device confirms, for at most 24 hours from its **first** use;
  each time new passwords replace the old. A code that was never used does not
  expire, so a boxed device still works months later.
- The confirmation proves the device has the reply. The device repeats it until
  the server answers.
- Retries wait longer each time (5 s doubling to 5 min).
- The device checks the code's form (10 allowed letters) before sending it.
- The code is asked only once the network is up and the time is set, and only
  without a saved login (or after a refusal, §7).
- The code screen has no countdown. A refused code says so and asks again at
  once.
- If the network drops before the reply, the device says so, keeps the code in
  memory only (never on disk) and retries. After a power cut it is typed again.

## 5. Later power-ons

Wi-Fi as today (§7b and §7c of [SPEC.md](SPEC.md)), then registration with the
saved password. No other screen. The SIP user name and password screens go.

## 6. Security rules

- HTTPS only, and the device checks the certificate.
- The server stores only a hash of each code.
- A serial is never locked: serials are visible to others, who could otherwise
  lock out the owner. Requests are limited per source address, and after 5
  wrong codes that address must wait before trying that serial again. The
  number of possible codes (about 40 trillion) makes guessing impractical.
- The answer to an unknown serial is the same as to a wrong code.
- Codes and passwords are never logged.
- A serial can be faked, so the code is the proof; the serial only ties the
  code to one device.

## 7. Compromised, lost or reset device

1. Admin **revokes** the serial: SIP password changed, current registration
   removed, list login deleted.
2. If the owner keeps the device (or has a new SD card), the admin **re-opens**
   it, which makes a new code, and gives that code to the owner only.
3. At its next registration the device is refused and shows "Enter activation
   code", after any call in progress. No reboot is needed.

Only a refusal (`401`/`403`) leads to that screen. With no network or no answer
the device keeps its password and retries. With the production settings it may
take up to 5 minutes to notice.

Limits: someone holding the device can use its saved passwords until it is
revoked, and a call already in progress is not cut by revoking.

## 8. Server

```text
device ──HTTPS──▶ Caddy (container) ──local socket──▶ enrolment service (host)
                    └─ serves peers.txt  (asks it       ├─ device records
                       about device logins)
                                                        └─ kamctl
```

The container can ask only "enrol this serial with this code". It cannot reach
Kamailio. The service on the host does the checks and creates accounts.

A record per device: serial, name, code hash, state (waiting, active, revoked),
whether a SIP account exists, when the code was first used, last change. Counts
of wrong attempts are kept in memory by the service, per address.

Changes to what exists:

- `peerlist.py` shows the device's name instead of the user name. Accounts made
  by hand (`alice`, `bob`) stay and show their user name.
- The peer list needs one login per device instead of one shared login.

## 9. Device

- Reuses `ACCOUNT <serial> <password>`: the SIP client already saves a login
  only after it has registered, and `NEED_ACCOUNT` already reports that there
  is none.
- New: reading the serial, the code screen, the HTTPS request, and saving the
  name and list login in an owner-only Lua file.
- The device's own address (to leave itself out of the list) follows from the
  serial.

## 10. Decided

- Codes: 10 lowercase letters (§2).
- Device records on the server: a Lua file.
- Every device sees every other; groups later if needed.
- The Wi-Fi screen is skipped while the saved network works. This replaces the
  earlier "ask at every power-on" (§7b of SPEC.md); built, enrolled devices only.
- Selling to others needs more than this design: backups of device records,
  updates in the field, privacy terms.

The steps to enrol a device in practice are in [ONBOARDING.md](ONBOARDING.md).

## 11. Tasks, one at a time

1. This design: **approved**.
2. Admin tool: add, list, revoke, re-open. **Built** (`server/enrol`), not yet
   tried on a server.
3. Enrolment logic: check a code, create the account, confirm. **Built**
   (`server/enrol/enrol.py`); the per-address limits and the list login come
   with task 4.
4. Web endpoint with limits: 4a service on a local socket (**built**,
   `server/enrol/service.py`); 4b web server and install (**built**, not
   yet installed); 4c a list login for
   each device and device names in the list (**built**, not yet installed).
5. Device side: 5a read the serial and talk to the server (**built**,
   `ui/src/softphone/Enrolment.java`); 5b register, save, confirm: the SIP
   client saves the device's logins and the app logic drives it (**built**,
   `EnrolFlow`, not used by the screens yet; check with `softphone/e2e/enrol.sh`);
   5c use the list login (**built**,
   `PeerSource`).
6. Device: setup screens. 6a the activation code screen (**built**; set
   `SOFTPHONE_ENROL`, see [spec](SPEC.md)); 6b skip the Wi-Fi screen while the
   saved network works (**built**).
7. Try one real device end to end.
