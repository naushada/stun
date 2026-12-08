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
web-bridge [-b address] [-p port] [-t token] [-d web-dir] [-P peers-file] [-S url] [-n serial] [-r seconds] -- client command...
web-bridge -p 8080 -P /tmp/peers.txt -- sip-client -c /usr/share/stun/config/sip-device.lua -a control
```

Then open `http://localhost:8080/`. Installed: `/usr/bin/web-bridge` and the page in
`/usr/share/stun/web/index.html`.

| Request | Does |
|---|---|
| `GET /` | the page |
| `GET /events` | server-sent events: `data: <line>` for each line the client writes. A browser that connects late first gets the last status line |
| `POST /command` | one line to the client: `CALL <sip-uri>`, `HANGUP` or `ACCOUNT <user> <password>`. Needs the header `X-Softphone: 1` |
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
  `HANGUP` and `ACCOUNT`. `QUIT` and `ENROL` are not accepted yet. Arguments are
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

## Not done

- **Enrolment** (activation code) and the **Wi-Fi screen**: not in the page yet.
- **Starting it at boot** and **a kiosk browser on the Pi**: not written.
- Same-origin only: the browser must open the page from the bridge itself.

## Tests

`test/web_bridge_test.py` (CTest `web-bridge`), with a stand-in client script:
routes, commands, the refusals above, token, the late browser, the client ending,
and a client that ignores `SIGTERM`.
