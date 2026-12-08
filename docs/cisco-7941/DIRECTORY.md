# Directory on the Cisco phone

Status: **task 1 under way (2026-12-08).** The phone accepts the config element and fetches the file; what it shows is not yet checked. Context: [BRINGUP.md](BRINGUP.md).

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

1. (**started**) **Hand-made directory.** Write one static XML file with two entries, serve
   it from the Mac over HTTP, put the address in the config (installed with
   `install-config.sh`), restart the phone.
   *So far (2026-12-08):* `<directoryURL>` as a direct child of `<device>`, after
   `</commonProfile>`, is accepted (the phone logs `DirectoryUrl http://…`) and the
   phone fetched `GET /directory.xml?locale=English_United_States&name=SEP002155D6AB60`
   (answered `200`, `text/xml`). The address in the config is a placeholder that
   `install-config.sh` fills with the Mac's address.
   *Done when:* the Directories button shows the two names, the phone's log shows
   the fetch, and the config element and the XML that worked are written in
   [BRINGUP.md](BRINGUP.md).
2. (**not started**) **Dial from an entry.** Pick an entry on the phone and call it
   (`alice`, then a numeric account if a name will not dial).
   *Done when:* the phone rings the other client with audio, and what the
   `Telephone` field must hold is written down.
3. (**not started**) **Generate the XML from `peers.txt`.** A small program turns the list
   into the XML, one entry per registered user, leaving the phone itself out.
   Tests first, with sample lists (none, one, special characters in a name).
   *Done when:* the output matches the list and bad input gives an empty
   directory, not an error page.
4. (**not started**) **Serve it.** An endpoint next to the peer list with the access rule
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
- A directory entry may not dial a non-numeric user name (task 2). Then the
  list is only useful for numeric accounts.
- The list reveals every registered name to anyone who can reach the endpoint.
