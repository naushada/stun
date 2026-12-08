# The softphone screen as a web page

Status: **open. The spike is done** ([`modules/web`](../modules/web/README.md),
committed `ead1703`); everything below beyond "the spike" is not started.

## Goal

The phone's screen is an HTML page served by a small program on the device and
shown by any browser: on the Pi's own display, or from a laptop or phone. It
replaces the Java/JavaFX screen, the SSH relay, the noVNC container and the native
Mac bundle, which all exist because the screen is not on the Pi. The SIP client,
its line protocol ([softphone/SPEC.md](SPEC.md) section 4) and the
"program with pipes" idea stay.

Why: no Java or JavaFX on a 1 GB Pi, the same page on any board with a browser
([hal.md](../docs/hal.md)), remote use for free, and quick changes to the layout.

## What the spike already gives

- `web-bridge`: starts `sip-client -a control` with pipes; `GET /` the page,
  `GET /events` (server-sent events), `POST /command` (`CALL`, `HANGUP`,
  `ACCOUNT`), `GET /peers` (from a file).
- A page with the status, the peer list (Up, Down, Enter, or taps), Call,
  Disconnect and a login form.
- Safety: localhost only, a token for other addresses, `Host`, `Origin` and
  custom-header checks, `DEVICE` lines never forwarded, one-line commands.
- 29 checks in the container, also with the real `sip-client`; it is in the image
  (not started at boot).

Not seen yet: the page in a browser, or a real call through it.

## Decisions to confirm first

| Question | Leaning |
|---|---|
| Replace the Java screen, or keep both for a while? | Keep both until step 7; remove Java only when the web screen does everything it does |
| Does the Pi's own display belong to the product? | Open; decides steps 6 and 7. If not, a phone or laptop browser is enough |
| Where does the peer list come from? | The bridge, with the device's login (as the Java screen does) |
| Remote use over the internet? | Not now; needs TLS and a login in front (Caddy on the VPS, a tunnel from the Pi) |

## Tasks, one at a time

In this order; each is finished, tested and committed before the next starts.
The same form as [ENROLLMENT.md](ENROLLMENT.md) section 11. A task that is one
source file with tests written first can also be given to the local model as a
prompt in [`tasks/`](tasks) (`scripts/llm-task.py`); none has been written yet.

0. The spike: **built** (`modules/web`), tested in the container only.

1. (**not started**) **Try the spike for real.** Run `web-bridge` against the Pi from the Mac,
   open the page, register, call `alice`, hang up. Fix what looks or acts wrong.
   *Done when:* a call is made and ended from the browser with sound both ways,
   and what was seen is written in `modules/web/README.md`.
   Needs the Pi, on a good power supply.
2. (**built**, tested in the container with a fake server; not tried against the real one) **Peer list from the server.** The bridge fetches `peers.txt` with the device
   list login (from the `DEVICE` line, kept inside the bridge) over HTTPS and
   refreshes it; the page reads `/peers` as now.
   *Done when:* the list matches the server's, and a wrong login or an offline
   server shows a clear message. Tests with a fake server.
3. (**built**, tested in the container with a fake server; not tried on a Pi) **Enrolment.** The page asks for the activation code; the bridge calls
   `/enrol` and `/confirm` with the Pi's serial number and sends `ENROL` to the
   client ([ENROLLMENT.md](ENROLLMENT.md)). `ENROL` becomes an
   allowed command, from the bridge only, never from the browser.
   *Done when:* a fresh Pi enrols from the page, as it did from the Java screen.
4. (**built**, tested in the container with a fake helper; not tried on a Pi) **Wi-Fi.** The bridge starts `wifi-helper` as a second program with pipes;
   the page shows the network list and asks for the password. Passwords never
   reach a log.
   *Done when:* a fresh Pi joins a 2.4 GHz network from the page and the saved
   network is used after a reboot.
5. (**built**, script tested in the container; not tried on a Pi) **Start at boot.** `softphone.service` runs the bridge (which starts the
   client) so the client and the web server come up together.
   *Done when:* after power-on the page is served and the Pi is registered, with
   nobody logged in.
   Chosen with `SOFTPHONE_ACTION=web`; `serve` stays the default because the client
   in control mode answers an incoming call with 486. **Open:** the web screen needs
   incoming calls (a call is answered from the page) before `web` can be the default:
   task 8.
6. (**not started**) **A browser on the Pi's own display** (only if the Pi's display is wanted).
   Add `meta-webkit` and the graphics stack to the build, run Cog (WPE WebKit)
   full screen as a systemd service on HDMI or DSI, and **measure** memory and
   start-up time on the Pi 3B before committing to it.
   *Done when:* power-on shows the phone screen with no login, and the numbers
   are recorded. Stop and reconsider if memory or speed is not acceptable.
7. (**not started**) **Retire the Java screen** (only after steps 1 to 5 hold, and 6 if wanted).
   Remove the JavaFX parts, `softphone/try`, the relay and the native Mac bundle,
   or keep what is still useful. Update [remote-ui](../docs/remote-ui.md).

8. (**not started**) **Incoming calls in control mode.** Today the client in control
   mode refuses an incoming call with `486 Busy Here` (SPEC.md section 4), so a
   device in `web` mode cannot be called, and `serve` (which auto-answers) takes no
   commands. This task lets one client do both, and is what makes `web` fit to be
   the boot default. It can be done before 6 and 7 (7 should not start without it,
   since the Java screen has the same gap). Three parts, each finished and
   committed before the next:
   - **8a. The client and the protocol** (**built and tested**) (`modules/sip/client`, SPEC.md section 4).
     A new event `INCOMING <sip-uri> [name]` (not `RINGING`, which means "the peer
     we called is ringing"), and the commands `ANSWER` and `DECLINE` (`DECLINE`
     answers `486`; `HANGUP` ends a call that is up). An incoming call that is not
     answered within a limit (30 s) ends with `ENDED not answered`. A second
     incoming call during a call, or while one is ringing, still gets `486`, and the
     caller is never named in a log line that holds a login. A setting
     `auto_answer` in the Lua config (or `-a serve` as now) answers at once, for a
     device with no screen. `CONNECTED` and `ENDED <reason>` follow as for an
     outgoing call. Update the tables in SPEC.md section 4 and the line
     "Incoming calls are refused with 486".
     *Done when:* tests with a fake caller show `INCOMING`, then `ANSWER` gives a
     call with media, `DECLINE` gives `486`, a timeout gives `ENDED`, and
     `auto_answer` needs no command. The existing control-mode tests still pass.
   - **8b. The bridge and the page** (**built and tested**; the page itself only by reading its code and the bridge tests, not yet in a browser). `ANSWER` and `DECLINE` become allowed commands
     from the browser. `INCOMING` is forwarded to the page and kept for a browser
     that connects late. The page shows who is calling, with **Accept** and
     **Decline** (Enter and Escape on the keyboard), then **Disconnect** during the
     call; an unanswered call disappears when `ENDED` arrives. The caller's name
     is shown as text only. Tests in `web_bridge_test.py` with the stand-in client,
     one for each new command and for a late browser.
     *Done when:* the stand-in client rings the page, and Accept, Decline and a
     missed call each end up in the right state.
   - **8c. The boot default.** `softphone-run` uses `auto_answer` when no screen is
     attached (`SOFTPHONE_AUTOANSWER=1`, the default for a device with no display)
     and the Accept button when there is one. Then `SOFTPHONE_ACTION=web` is
     the default in `softphone.env`, `serve` stays for a device with no page, and
     the README and `yocto/README.md` say so.
     *Done when:* on a Pi, a call from the Cisco phone is answered by the page's
     Accept button, and by itself with `SOFTPHONE_AUTOANSWER=1`, with sound both ways.
     Needs the Pi.

Not in this task: video, the wheel hardware (input is keyboard events for now),
TLS for remote use, the ESP32 version.

## Risks

- A kiosk browser may be too heavy for the Pi 3B (step 6): the plan stops there
  if so, and the web UI is then for phones and laptops.
- The page and its flows are a rewrite of the Java screens, with their own tests.
- A local web server that can place calls is an attack surface: keep the checks
  in the spike, add a test for each new endpoint, and never log a login.

## How to run the existing checks

```sh
podman build -t sofia:latest . && podman run --rm sofia:latest sh -c 'cd /app && ctest --test-dir build -R web-bridge --output-on-failure'
```
