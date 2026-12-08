# Directory on the Cisco phone

Status: **tasks 1 to 3 done (2026-12-08):** the phone shows a hand-made list under the Directories button, an entry dials, and `server/peerlist/ciscodir.py` turns the peer list into that list. Task 4 (serving it, port 80 first) is under way. Context: [BRINGUP.md](BRINGUP.md).

## 1. Goal

The Cisco phone shows who is registered on the SIP server, and a user picks a
name to call it. Today the phone has only its own line: a SIP phone knows no one
else, and the **Directories** button has nothing behind it because the config
has no directory address.

The list already exists for the softphone: [server/peerlist](../../server/peerlist/README.md)
turns `kamctl ul show` into `peers.txt` (lines like `sip:bob@VPS_IP:5080 bob`)
behind Caddy with a login. This task serves the same list in the form the phone
reads.

```text
VPS: kamctl ul show --> peers.txt --> new endpoint --> Cisco XML --HTTP--> phone
                                     (next to Caddy)   Directories button
```

## 2. What is known and what is not

| Known | Not known (find out in task 1) |
|---|---|
| The phone fetches a directory from a URL in its config and shows entries it can dial | The exact config element for this firmware (9.2(1) SIP) and where it goes in `SEP<MAC>.cnf.xml` |
| The usual format is `CiscoIPPhoneDirectory` (`Title`, `Prompt`, `DirectoryEntry` with `Name` and `Telephone`) | Whether this firmware wants the `Telephone` as digits only, or dials a SIP user name such as `alice` |
| The phone's web page shows what it fetched: `device.statistics.consolelog` ([BRINGUP.md](BRINGUP.md), "The phone's own web pages and logs") | Whether its HTTP client accepts plain HTTP, basic authentication, or only an open address (HTTPS needs certificates on the phone) |

## 3. Decisions to make

| Question | Leaning |
|---|---|
| Open to the internet? | No. The list shows every registered user name. Keep it on the LAN, or behind a login that the phone can send (task 2 decides) |
| Where does it run? | On the VPS next to the peer list, reusing `peers.txt`; or on the Mac or the Pi for the first try |
| Names that cannot be dialled from a keypad (`alice`, `bob`) | Test whether the phone dials a name from a directory entry. If not, add numeric accounts and list those |
| The IP domain | The phone calls under `217.217.253.235`; the list may show `in-media.duckdns.org`. The entry must use the domain the call lookup needs ([BRINGUP.md](BRINGUP.md) §8) |

## 4. Tasks, one at a time

Each is finished, tested and committed before the next starts.

1. (**done**) **Hand-made directory.** Write static XML, serve it from the Mac over HTTP,
   put the address in the config (installed with `install-config.sh`), restart
   the phone.
   *Done when:* the Directories button shows the names, the phone's log shows the
   fetch, and the config element and the XML that worked are written in
   [BRINGUP.md](BRINGUP.md).
   *Found (2026-12-08):*
   - The element is `<directoryURL>`, a direct child of `<device>`, after
     `</commonProfile>`. The phone logs `DirectoryUrl http://…` at start.
   - It must return a **`CiscoIPPhoneMenu`**, not a directory. The first try
     returned a `CiscoIPPhoneDirectory` there: the phone fetched and parsed it
     with no error and showed nothing. The Directories button then listed only
     Missed, Received and Placed Calls.
   - With a menu (`directory-sample.xml`, one `MenuItem` "Registered users"
     whose `URL` is `users.xml`) the phone adds it as **item 4** of the
     Directories menu (press `4`). Selecting it fetches `users.xml`, a
     `CiscoIPPhoneDirectory` (`users-sample.xml`: `Name` and `Telephone` per
     entry), and shows the names.
   - Plain HTTP, no login, `Content-Type: text/xml`. The phone asks for the menu
     as `GET /directory.xml?locale=English_United_States&name=SEP<MAC>`, and for
     the page without a query. The files are fetched each time the button is
     pressed, so a change needs no restart.
   - Python's `http.server` sends `.xml` as `application/xml`; the trial used a
     small handler that sends `text/xml` (see [BRINGUP.md](BRINGUP.md) §6).
   - The list shown is only what the file holds. The phone does not know who is
     registered.
2. (**done**) **Dial from an entry.** Pick an entry on the phone and call it
   (`alice`, then a numeric account if a name will not dial).
   *Done when:* the phone rings the other client with audio, and what the
   `Telephone` field must hold is written down.
   *Found (2026-12-08):* an entry with the bare user name in `Telephone`
   (`00000000cbc8edf5`) dials `sip:<name>@217.217.253.235`; the phone adds the
   domain it uses. The call rang the Pi (serve mode), was answered, and carried
   clear audio both ways. Three things had to be right first, none in the
   directory: the server accepts the IP as a call domain, the callee runs in
   `serve` mode, and the callee's account exists (see [BRINGUP.md](BRINGUP.md) §8
   and §6). A name with letters dials as well as digits.
3. (**done**) **Generate the XML from `peers.txt`.** A small program turns the list
   into the XML, one entry per registered user, leaving the phone itself out.
   Tests first, with sample lists (none, one, special characters in a name).
   *Done when:* the output matches the list and bad input gives an empty
   directory, not an error page.
   *Result:* [`server/peerlist/ciscodir.py`](../../server/peerlist/ciscodir.py), tested by
   `test_ciscodir.py` (24 tests, run with `podman build server/peerlist`, together
   with the 12 of the peer list). `ciscodir.py --in peers.txt --out users.xml
   [--exclude USER]` writes a `CiscoIPPhoneDirectory`:
   - `Name` is the name in the list (a device name, else the user); `Telephone` is
     the bare user name, which the phone dials under its own domain (task 2).
     No address or port is published.
   - Names are cleaned: control characters dropped, XML escaped, cut at 32
     characters; non-ASCII stays (UTF-8). The order of the list is kept, each user
     once, the phone's own user left out with `--exclude`.
   - Bad lines are skipped; an error page, binary data, a missing or undecodable
     file give a well-formed directory with no entries (the command exits 1 for a
     missing or unreadable file, and the old list is replaced, so no stale names).
   - At most **32 entries** (`LIMIT`) and 32 characters per name (`NAME_LIMIT`).
     These come from the size of a Cisco XML object page and are **not verified on
     this phone**: task 4 should test a list longer than one page.
   - Written in one step (temporary file, then rename), mode 644, like `peers.txt`.
4. (**started 2026-12-08**) **Serve it.** First version: plain HTTP on port 80 from the VPS, no login, the phone's own user left out (`--exclude`). Code in the repo (`ciscodir.py --menu-out`, the Caddy `http://` block, `CISCO_ARGS` in `softphone-peers.service`); not yet installed or tried on the phone. A login or secret path comes after it works. An endpoint next to the peer list with the access rule
   task 1 found out, and no way to read anything else.
   *Done when:* the phone shows the live list, a user appears within about 20 s
   of registering and leaves as quickly, and a wrong request gets nothing.
5. (**not started**) **Install and document.** Install on the VPS (or wherever it runs),
   add it to [server/peerlist/README.md](../../server/peerlist/README.md), and
   record the steps and the check in [BRINGUP.md](BRINGUP.md).

Not in this task: call history, speed dials, a search by name, XML services
beyond the directory, and a list for other phone models.

## 5. Risks

- The old HTTP client may not accept the address, the format, or a login. Task 1
  finds out before anything else is built; stop and reconsider if it only works
  without a login and the list must stay private.
- (Settled in task 2: an entry with a non-numeric user name dials.)
- The list reveals every registered name to anyone who can reach the endpoint.
