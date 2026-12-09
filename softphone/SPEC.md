# Softphone specification

Status: **the launcher (section 2), the messages (section 4) and the SIP
client's control mode (section 6) are built. The Java UI (JavaFX, Java 25) is
in [`ui`](ui). The whole chain passes an end-to-end check in a container
([`e2e/run.sh`](e2e/run.sh)): virtual display, local registrar, test tone. It
has not run on a real screen, with a real wheel or with sound hardware.**

## 1. Goal (Decided)

A lightweight softphone with a Java user interface:

- two buttons: **Call** and **Disconnect**;
- a **wheel** to select the peer, like the BlackBerry thumb wheel: roll to move
  through the list, press to call the selected peer, press again to hang up
  (a press within 1 s of starting or ending a call is ignored);
- the peer list is filled by the softphone from an **HTTP query**;
- Call rings the peer selected on the wheel.

The first phase is **voice only**. Video is a later phase (section 8).

## 2. Processes (Decided)

A small C program, the launcher, spawns the Java UI and the C++ SIP client and
sets up the pipes between them. It is built as
[`softphone-launcher`](launcher/src/launcher.c) (see its [README](launcher/README.md)):

```sh
softphone-launcher [-g <grace-ms>] <ui command...> -- <client command...>
```

The client side is `sip-client -a control` (section 6):

```sh
softphone-launcher <ui command...> -- sip-client -c sip.lua -a control
```

```text
              launcher (C)
              spawns both, creates 2 pipes
             /                          \
   Java UI  ───── commands ─────▶  C++ SIP client
            ◀──── events ───────
```

| Part | Does |
|---|---|
| Launcher (C) | Creates the pipes, starts both programs, cleans up |
| UI (Java) | Buttons, wheel, HTTP peer list, shows call state |
| SIP client (C++, `modules/sip`) | Registration, signalling, NAT traversal, RTP, microphone and speaker |

## 3. Pipes (Proposed; the launcher does this)

- Two pipes, one per direction.
- Connected to **stdin and stdout** of both programs: Java cannot easily use
  other inherited descriptors.
- **Logs go to stderr** (the C++ logger's default). Nothing else may be written
  to stdout by either program.
- Each process closes the pipe ends it does not use, otherwise end of file is
  never seen.

## 4. Messages (Decided)

Parsing and formatting are implemented in
[`modules/sip/control`](../modules/sip/control/inc/control_protocol.h) and used
by the SIP client's control mode.

UTF-8, one message per line, words separated by one space.

- A line ends in `\n` only. `\r\n` is rejected, so Java must not use the
  platform line separator.
- A line is at most 512 bytes, not counting the `\n`.
- `<sip-uri>` starts with `sip:`. `sips:` is not accepted.
- `<username>`: 1 to 64 of letters, digits, `.`, `_`, `+`, `-`.
- `<password>`: the rest of the line, 1 to 64 printable ASCII characters,
  spaces included. It is never logged.
- Incoming calls: see the rules in section 4 (`INCOMING`, `ANSWER`, `DECLINE`).

| Java to C++ | Meaning |
|---|---|
| `CALL <sip-uri>` | Call the peer |
| `HANGUP` | End or cancel the current call. While an incoming call rings it declines it |
| `ANSWER` | Answer the incoming call that is ringing |
| `DECLINE` | Refuse the incoming call that is ringing (`486`) |
| `ACCOUNT <username> <password>` | Try this SIP login; keep it if registration succeeds |
| `ENROL <username> <password> <list-password> <name>` | As `ACCOUNT`, and save the enrolled device's list login and name with it ([enrolment](ENROLLMENT.md)) |
| `CONFIRMED` | The enrolment server has been told the device has its logins |
| `QUIT` | Hang up, unregister and exit |

| C++ to Java | Meaning |
|---|---|
| `REGISTERED` | Registration succeeded |
| `REGISTER_FAILED <code>` | Registration refused or failed |
| `RINGING` | The peer we called is ringing |
| `INCOMING <sip-uri> [name]` | A call is coming in and rings. Answer with `ANSWER` or `DECLINE`. `name` is the caller's display name, if it sent one; show both as text only |
| `CONNECTED` | The call is up |
| `ENDED <reason>` | The call finished, failed or was cancelled. For an incoming call: `declined`, `not answered`, `caller cancelled`, `peer hung up` |
| `ERROR <text>` | For example: no microphone, unknown command |
| `NEED_ACCOUNT` | No usable login is saved: send `ACCOUNT` |
| `DEVICE <list-password> <sip-password or -> <name>` | At startup and after `ENROL`, for an enrolled device. The SIP password is given only until `CONFIRMED`. Never log this line |

`<text>` and `<reason>` run to the end of the line.

## 5. Failures (Proposed)

- Either side dies: the other sees end of file. The SIP client hangs up and
  exits; it must not stay in a call nobody can end.
- The SIP client ignores `SIGPIPE` and handles the write error.
- Reading and writing pipes must not stall the SIP or audio threads.
- The launcher stops the surviving program: after end of file it has the grace
  period (default 5 s) to finish, then gets `SIGTERM`, then `SIGKILL`. `SIGTERM`,
  `SIGINT` or `SIGHUP` to the launcher stops both, starting at `SIGTERM`.
- The launcher returns 0 only if both programs exit with 0 on their own, 2 for a
  usage error, and 1 otherwise.
- The SIP client must also hang up on `SIGTERM` and `SIGINT`: Ctrl-C in a
  terminal reaches it directly.

## 6. The SIP client

`sip-client -a control` stays registered, takes the commands of section 4 on
stdin and writes events to stdout. Anything else the program or its libraries
print goes to stderr.

- `QUIT`, end of file, `SIGTERM` and `SIGINT` hang up, unregister and exit.
- It also exits if events cannot be written (nobody is reading).
- `HANGUP` works while calling, ringing or connected. If the peer does not
  confirm within 2 s, the call is dropped anyway.
- `REGISTERED` is reported once, not on every refresh.
- A failed registration is retried after 5 s, doubling up to 5 minutes.
  `401`, `403` and `407` wait 5 minutes at once, so that a wrong password does
  not get the address banned. `REGISTER_FAILED` is reported for every attempt.
  Set `register_retry_ms` and `register_retry_max_ms` in the Lua config to
  change the waits.
- A second `CALL` during a call gets `ERROR already in a call`.
- An incoming call rings (`180`) and sends `INCOMING`. `ANSWER` gives `200` with the
  media, then `CONNECTED`; after that it is a call like any other (`HANGUP`, `ENDED`,
  the no-audio limit). `DECLINE` (or `HANGUP`, or `QUIT`, while it rings) answers `486`
  and sends `ENDED declined`. A call nobody answers within `ring_timeout_ms` (30 s)
  gets `480` and `ENDED not answered`; a caller that gives up gives
  `ENDED caller cancelled`. `ANSWER` or `DECLINE` with no call ringing is
  `ERROR no incoming call`.
- Only one call at a time: a second `INVITE` while one rings or is up gets `486 Busy Here`
  and no event. An `INVITE` without an SDP offer gets `488`.
- `auto_answer = true` in the Lua config answers at once (`INCOMING`, then `CONNECTED`),
  for a device with no screen.
- The log says "incoming call" without naming the caller: a URI can hold a login.
- A call from an enrolled device carries its name as the caller's display name in the
  `From` header (`"Kitchen"<sip:<serial>@server>`), so the callee's phone shows the
  name, not the serial number. Only plain printable characters are sent (no quote or
  backslash), at most 32. An account set by hand has no name unless `display_name` is set in the Lua config
  (an enrolled device's own name wins; `SIP_DISPLAY_NAME` sets it in the shipped configs); without either, `From` stays plain.
- A call that has had no audio packet from the peer for 30 s is ended: the client
  sends `BYE` and reports `ENDED no audio from peer`. This covers a hang-up
  (`BYE`) that never arrived. Set `media_timeout_ms` in the Lua config to change
  the time; `0` turns it off.
- With `account_file` set in the config, a saved login replaces the configured
  user and password at startup. Without any login it sends `NEED_ACCOUNT`.
- `ACCOUNT` answers with `REGISTERED` and saves the login, or with
  `REGISTER_FAILED` and goes back to the earlier one. It is refused during a
  call. A previous username stays registered on the server until it expires.
- With `SOFTPHONE_SETUP=1` the UI asks for the SIP username and password at
  startup (§7b) and sends `ACCOUNT`. Without it, it only shows "No SIP account".
- `CALL` is attempted even if registration failed.

Still missing:

| Needed | Today |
|---|---|
| Commands handled during the STUN query | They wait until it answers or times out |
| Real microphone and speaker | Opens ALSA; never tried on real hardware (see [configuration](../docs/configuration.md#real-audio-in-production)) |
| Echo cancellation, or require a headset | None |

## 7. Open questions

1. **Incoming calls:** must the softphone receive them? If so, add
   `INCOMING <sip-uri>` and a way to answer (perhaps the Call button).
2. **Target hardware and OS**, and what drives the wheel (touch, mouse, a
   physical knob).
3. **HTTP peer list:** the format is decided: plain UTF-8 text, one peer per
   line, the SIP address, one space, then the name (which may contain spaces):

   ```text
   sip:alice@example.com:5080 Alice
   sip:bob@example.com:5080 Bob
   ```

   The UI takes these at startup (the launcher passes the environment on):

   | Setting | Meaning |
   |---|---|
   | first argument, or `SOFTPHONE_PEERS_URL` | Where the list is |
   | `SOFTPHONE_PEERS_USER`, `SOFTPHONE_PEERS_PASSWORD` | Basic login; needs `https` unless the server is on this machine |
   | `SOFTPHONE_PEERS_REFRESH` | Seconds between refreshes (default 30, at least 5) |
   | `SOFTPHONE_SELF` | Own SIP address, left out of the list |
  | `SOFTPHONE_WIFI` | The `wifi-helper` command (split at spaces): show the Wi-Fi screen first |
  | `SOFTPHONE_SETUP` | `1`: ask for the SIP login at startup. Use with `config/sip-device.lua` |
  | `SOFTPHONE_ENROL` | The enrolment server (`https://name`): ask for an activation code instead, and use the device's own peer list ([enrolment](ENROLLMENT.md)). The first argument and `SOFTPHONE_SETUP` are then not needed; use with `config/sip-device.lua` |
  | `SOFTPHONE_SERIAL` | Instead of the Raspberry Pi's serial number (8 to 32 hex digits), for trying enrolment on another machine |

   A failed query is retried after 5 s, doubling to 5 minutes, and the old list
   stays; a refused login waits 5 minutes at once. A list that arrives during a
   call is shown after it. If the chosen peer disappears, the next press of Call
   only warns.
4. **Configuration:** how the account and password reach the client (today:
   environment variables, see [configuration](../docs/configuration.md)); the
   launcher would pass them on.
5. *Decided:* Java 25 and JavaFX.
6. Whether the softphone runs in a container (sound card and display must then
   be passed in) or directly on the device.

## 7a. No keyboard on the device (Decided, not built)

A small on-screen keyboard for occasional settings, driven by the wheel: roll
along a strip of characters, press to choose one. The strip has its own
Enter/Return key, which saves what was typed.

## 7b. Setup at power-on

*Built:* the SIP login screens, tried on a virtual display and a local server.
The Wi-Fi screen is described in §7c. *Not done:* the entered user name does not set
`SOFTPHONE_SELF`, so the peer list may include the device itself.

At every power-on the softphone asks for the Wi-Fi details, then the SIP login.
Whatever is not entered keeps the value supplied earlier.

*Decided:*

- Each screen counts down 15 s, then uses the earlier values. Any input within
  that time (a roll, a press or a key) stops the countdown for good on that
  screen, which then waits for the user to finish.

*Proposed:*

- With nothing saved yet, there is no countdown: it waits.
- New values replace the saved ones only after they have worked (Wi-Fi
  connected, SIP registered), so a typing mistake cannot lock the device out.
- Passwords are masked, never logged, and saved readable by the softphone only.

*Decided, what each screen asks for:*

- **Wi-Fi:** pick a network from a scanned list, type only its password.
- **SIP login:** username and password only; the server address is preset.
- **Peer list login:** a separate one, preset; not asked on the device.

## 7c. Wi-Fi screen

*Built:* `wifi-helper` (`modules/wifi`), tested against a fake
`wpa_supplicant` only, and the screen in the UI, tested with a stand-in helper.

Wi-Fi is managed by `wpa_supplicant`, without NetworkManager or ConnMan.

```text
UI ──pipes──▶ wifi-helper ──control socket──▶ wpa_supplicant
```

- `wifi-helper` is a small C++ program started by the UI. It needs no root:
  `wpa_supplicant` gives its control socket to a group the softphone is in.
- Lines, as in §6. Commands: `SCAN`, `CONNECT <ssid-as-hex> <password>`,
  `USE_SAVED`, `QUIT`; no password for an open network. Events:
  `NETWORK <ssid-as-hex> <signal> <open|secured>`, `SCAN_END`,
  `CONNECTED`, `FAILED <text>`, `ERROR <text>`, `NEED_NETWORK` (nothing saved). Hex because a network name can
  hold any bytes.
- The network is saved with `lua_file::write_table()` (owner only), and only
  after it has connected. For a WPA2 network the
  file holds the 64-digit key derived from the password (PBKDF2-HMAC-SHA1, the
  network name as salt, 4096 rounds), not the password. A WPA3 (SAE) network
  needs the password itself, so that one is saved as typed. `wpa_supplicant` does not save it itself.
- The UI shows this screen before the SIP login: pick a network with the wheel,
  then type its password. The list also offers the saved network, "Scan again"
  and "Skip Wi-Fi" (for a wired device).
- With a saved network the list counts down 15 s and then uses it, also after a
  failed attempt, so a device left alone recovers once its network is back.
- Enrolled devices (`SOFTPHONE_ENROL`) connect to the saved network without
  asking. The list appears only if nothing is saved or the attempt fails.
  Pressing the wheel on "Connecting to Wi-Fi" opens the list once that attempt
  ends. A saved network that connects but has no internet is not detected.
- First version: WPA2/WPA3 personal and open networks. No hidden or enterprise
  networks.
- Unix socket I/O goes through a new `framework` wrapper.
- Tests use a fake `wpa_supplicant` socket. Real Wi-Fi can only be tried on the
  Pi.

## 7d. The screen as a web page (proposed)

Instead of the Java screen, a small web server on the device (`modules/web`)
could show the same screen as an HTML page in any browser, with the SIP client
unchanged behind the same line protocol. A spike exists; the plan and its tasks
are in [WEB-UI.md](WEB-UI.md).

## 8. Later phase: video

*Decided:* no video for now; it comes after voice works on real hardware.
Nothing below is built or designed in detail, and no video packages are added to
the `Dockerfile` or the image until then.

It would need:

- camera capture and video display (for example V4L2 or GStreamer);
- a video codec such as H.264 or VP8, preferably hardware-accelerated;
- a second media stream in SDP, with its own RTP/RTCP ports;
- video packetisation, keyframe recovery, bandwidth control and lip sync;
- a video area in the Java UI; video frames must not go through the control
  pipes.

It also affects the choice of board (camera, display, hardware codec), so keep
it in mind when answering the questions in [the Yocto spec](../yocto/SPEC.md).
