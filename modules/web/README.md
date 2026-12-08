# web-bridge (spike)

A small web server that lets a browser drive the SIP client: the same line
protocol and the same "program with pipes" idea as the launcher, with HTTP in
place of the Java UI. Status: **a spike.** It builds and passes its tests in the
container and was tried with the real `sip-client` there (it reported
`NEED_ACCOUNT`). It has **not** been tried on the Pi or with a real call, and
the page has been looked at by nobody yet.

The plan to turn this into the product screen is a task:
[softphone/WEB-UI.md](../../softphone/WEB-UI.md).

```text
browser ──HTTP──▶ web-bridge ──stdin/stdout pipes──▶ sip-client -a control
                  (127.0.0.1)   lines of softphone/SPEC.md section 4
```

```sh
web-bridge [-b address] [-p port] [-t token] [-d web-dir] [-P peers-file] [-S url] [-E url] [-w wifi-helper] [-W seconds] [-n serial] [-r seconds] -- client command...
web-bridge -p 8080 -P /tmp/peers.txt -- sip-client -c /usr/share/stun/config/sip-device.lua -a control
```

Then open `http://localhost:8080/`. Installed: `/usr/bin/web-bridge` and the page in
`/usr/share/stun/web/index.html`.

| Request | Does |
|---|---|
| `GET /` | the page |
| `GET /events` | server-sent events: `data: <line>` for each line the client writes. A browser that connects late first gets the last status line |
| `POST /command` | one line to the client: `CALL <sip-uri>`, `HANGUP`, `ANSWER`, `DECLINE` or `ACCOUNT <user> <password>`. Needs the header `X-Softphone: 1` |
| `POST /enrol` | the activation code, as the body (with `-E`): `204` taken, `400` not a code, `409` no code is asked for now |
| `POST /wifi` | an answer of the Wi-Fi screen (with `-w`): `choose <key>`, `password <text>`, `cancel` or `interrupt`; `204`, or `400` for anything else |
| `GET /peers` | the peer list (`sip:... name` per line): from the server with `-S`, else the file given with `-P`. With `-S` the header `X-Peers-Status` is `ok`, `no-login`, `refused`, `unreachable` or `bad`, and the body is the last good list |

## Safety

- Listens on `127.0.0.1`. Another address (`-b`) is refused unless a token is
  set (`-t`, or `WEB_BRIDGE_TOKEN`, which keeps it out of `ps`); the browser then
  sends it as `X-Token`. The page itself needs no token and reads it from the
  address (`#token=...`), which is not sent to the server. **No TLS**: a token
  over plain HTTP on a network can be read. Remote use needs TLS in front
  (the VPS runs Caddy; the Pi has no web server).
- A web page on another site must not drive the phone: the `Host` must be a
  local name (against DNS rebinding), an `Origin` must be this site, and
  `/command` needs the custom header, which makes a browser ask first.
- Commands are one line, at most 512 bytes, no control byte, and only `CALL`,
  `HANGUP`, `ACCOUNT`, and `ANSWER` and `DECLINE` (no argument). `QUIT` and `ENROL` are not accepted yet. Arguments are
  never logged.
- `DEVICE` lines (they carry a login) are **not** forwarded to the browser.
- The page writes everything it receives with `textContent`, never as HTML, and
  is served with a Content-Security-Policy.

## Peer list from the server

`-S https://server/device/peers.txt` makes the bridge fetch the list itself, every
`-r` seconds (30), with a `curl` child process. The user name is `-n` (default: the
Pi's serial number); the password is the list password from the client's `DEVICE`
line, kept inside the bridge and given to curl on its standard input (not on the
command line). Only `sip:` lines are kept, without the device's own entry. A failed
fetch keeps the last good list and sets `X-Peers-Status`; the page shows a note.
No fetch is made until the client has sent its `DEVICE` line.

## Enrolment

The steps for a new device, end to end, are in [softphone/ONBOARDING.md](../../softphone/ONBOARDING.md),
including opening this page over an SSH tunnel.

`-E https://name` (plain `http` only to this machine, for tests) turns on enrolment
([ENROLLMENT.md](../../softphone/ENROLLMENT.md)); `-n` must be the device's serial
number (default: the Pi's). The list is then fetched from `<name>/device/peers.txt`
unless `-S` is given.

- The client's `NEED_ACCOUNT` is not forwarded; the page gets `NEED_CODE [reason]`
  and shows a code form. After a code, it gets `ENROLLING [reason]` (such as
  "Trying again: cannot reach the server") until the client is registered.
- The browser sends only the code. The bridge posts `/enrol`, writes `ENROL ...`
  to the client, waits for its `DEVICE` line, posts `/confirm`, then writes
  `CONFIRMED`. Retries wait 5 s, doubling to 5 min; a `429` waits its `Retry-After`.
  A refused code asks again at once. A revoked device asks for a code again.
- The logic is `src/enrol.cpp` (no I/O; `test/enrol_test.cpp`), a port of
  `EnrolFlow.java` and `Enrolment.java`. The codes and passwords never reach the
  browser, a log or a command line (curl reads them from its standard input).
- With `-w`, the server is not asked until the Wi-Fi screen is done. The right time
  (the Pi has no clock until the network sets it) is not waited for: a request made
  too early fails and is retried.

## Wi-Fi

`-w "wifi-helper -i /run/wpa_supplicant/wlan0"` starts `wifi-helper` as a second
program with pipes ([SPEC.md](../../softphone/SPEC.md) section 7c). The words are
split at spaces. Its steps are `src/wifi.cpp` (no I/O; `test/wifi_test.cpp`), a port
of `WifiFlow.java`.

- The page gets `WIFI {json}` (`kind` auto, waiting, list, password or done; a
  title; the items; the countdown seconds) whenever the screen changes, also when
  it connects late. While the screen is not `done` it hides everything else.
- Tapping an item sends `choose <key>`: the saved network, a found network (its
  name as hex), "Scan again" or "Skip Wi-Fi". A secured network asks for the
  password. With a saved network the list counts down (`-W`, 15 s) and then uses it.
- With `-E` the saved network is tried first, unasked; the list appears only if
  nothing is saved or it fails. Tapping the title while it connects opens the list
  once the attempt ends.
- A password goes from the page to the helper and nowhere else: not to the
  browser, not to a log (only the first word of a command is logged). A password
  with a control byte is refused. If the helper ends, the screen is done.

## Not done

- **A kiosk browser on the Pi**: not written.
- **At boot:** `SOFTPHONE_ACTION=web` (the default) in `/etc/softphone/softphone.env` makes
  `softphone.service` run the bridge (`softphone-run`, tested by
  `scripts/test-softphone-run.sh`). The page is served on `SOFTPHONE_WEB_ADDRESS:SOFTPHONE_WEB_PORT`
  (127.0.0.1:8080), at once and with no network; the client is started by the bridge
  and waits for the SIP server's name itself. `SOFTPHONE_ENROL=https://...` turns on
  the activation code screen. Another address than 127.0.0.1 gets a token, made at
  the first start in `/var/lib/softphone/web-token`: open `http://device:8080/#token=...`.
  `web` is the default of the image. An incoming call rings the page (Accept, Decline),
  or is answered at once when `SOFTPHONE_AUTOANSWER=1`; unset, that is the case when no
  display is connected (nothing in `/sys/class/drm` says `connected`). `serve` stays for a
  device with no page. The call itself is not yet tried on a Pi.
- Same-origin only: the browser must open the page from the bridge itself.

## Tests

`test/web_bridge_test.py` (CTest `web-bridge`), with a stand-in client script:
routes, commands, the refusals above, token, the late browser, the client ending,
and a client that ignores `SIGTERM`.

## Incoming calls

When the client reports `INCOMING <sip-uri> [name]`, the page shows the caller (the name if
there is one, else the address, as text only) with **Accept** and **Decline**. **Enter**
accepts and **Escape** declines; an Enter within a second of the ring is ignored, so a key
already on its way does not take a call. After Accept the page shows **In a call** and
**Disconnect**. A call that nobody answers, or that the caller cancels, ends with
`ENDED ...` and the page goes back to **Ready**. A browser that connects while the phone rings
is told who is calling. The client answers by itself when `auto_answer = true` is set in its
Lua config (a device with no screen).
