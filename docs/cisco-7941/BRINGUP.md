# Cisco CP-7941G bring-up

Status: **done 2026-12-07. The phone runs Cisco 9.2(1) SIP firmware, is
registered with Kamailio over TCP, and a test call from a Mac client reached it
and carried audio both ways.** Open: the handset earpiece is silent (the speaker
works). The clock needed an NTP address, not a host name (§6).

A refurbished CP-7941G (V2) was made to register with the Kamailio server on
`in-media.duckdns.org:5080`, from a Mac on the same LAN. This page records what
was set up, what went wrong and why, so that the next phone takes an hour, not
a day.

| Item | Value |
|---|---|
| Model | CP-7941G, hardware revision 2, bought refurbished |
| MAC / name | `00:21:55:D6:AB:60` / `SEP002155D6AB60` |
| Firmware before | Boot image only after a factory reset (see §4) |
| Firmware after | Cisco 9.2(1) SIP, load `9-2-1TH1-13` |
| SIP server | `in-media.duckdns.org:5080` (Kamailio), TCP |

## 1. Files in this folder

| File | What it is |
|---|---|
| `SEP002155D6AB60.cnf.xml` | The phone's config. The user and password are placeholders (`SIP_USER`, `SIP_PASSWORD`). Never commit real ones. |
| `DIRECTORY.md` | Task: a directory of registered users on the phone (task 1 done). |
| `directory-sample.xml`, `users-sample.xml` | The menu and the list the phone shows under Directories (hand-made, task 1). |
| `install-config.sh` | Puts the config on the TFTP server with the real account and the directory URL filled in (second argument; default the trial server on this Mac); asks for the password. |
| `firmware/` | Cisco 9.2(1) SIP firmware for the 7941G/7961G and its checksums. |
| `dnsmasq-phone.conf` | DHCP and TFTP for an isolated network, used once to recover the firmware (§5). |
| `BRINGUP.md` | This page. |

The firmware is in `firmware/`: the eight files of Cisco's package
`cmterm-7941_7961-sip.9-2-1.tar` (SIP, release 9.2(1), load `9-2-1TH1-13`),
unpacked, with `SHA256SUMS` (check with `cd firmware && shasum -a 256 -c SHA256SUMS`).
The original `.tar` has SHA-256
`aeeea7eaec789ec9c8b0fe2e79a5bc0f8737d7b77e401189f2d072bc8c0a4d6b`.

```text
term41.default.loads  term61.default.loads  SIP41.9-2-1S.loads
jar41sip.9-2-1TH1-13.sbn  cnu41.9-2-1TH1-13.sbn  apps41.9-2-1TH1-13.sbn
dsp41.9-2-1TH1-13.sbn  cvm41sip.9-2-1TH1-13.sbn
```

These are Cisco's files, from the Cisco download pages. The CP-7941G is
end-of-life and no longer supported, and they are kept here so that another
phone can be recovered without a Cisco account. They are Cisco's property: this
repository does not grant any right to them.

## 2. How the phone starts (what to expect)

On every start the phone gets an address by DHCP, then fetches by **TFTP**:

1. `CTLSEP<MAC>.tlv`, `ITLSEP<MAC>.tlv`, `ITLFile.tlv`: trust lists.
2. `SEP<MAC>.cnf.xml.sgn`, `XMLDefault.cnf.xml.sgn`: signed config files.
3. `SEP<MAC>.cnf.xml`: the plain config. This is the one we serve.
4. `term41.default.loads`: the firmware index; it installs a new load if the
   version differs.

"File not found" for the first two groups is **normal**: the server has none of
them. The phone then falls back to the plain config.

The phone needs its TFTP server on every start. The router cannot give it one
(§3), so the address is saved on the phone (§6).

## 3. Network facts

| Fact | Detail |
|---|---|
| LAN | `192.168.1.0/24`, router `192.168.1.1` (Microscan EPON, firmware V4.0.1-250923) |
| Router DHCP | Sends option 66 `tftp://0.0.0.0`. Its admin page has **no** field to change it. |
| Phone power | A **PoE switch** powers it. A passive "48 V" gigabit injector did not (the phone expects 802.3af or Cisco inline power). |
| Seeing the phone's packets | The phone is on a switch, so the Mac sees only broadcasts and traffic sent to the Mac. SIP packets must be captured **on the VPS**. |

## 4. What went wrong, in order

| Symptom | Cause | Fix |
|---|---|---|
| "Registering" forever, requests for `*.sgn` files | Old CallManager config cached in the phone (the refurbisher's) | Factory reset (§7) |
| After the reset, stuck on "Upgrading", restart loop, no menus, no ports open | Reset left only the boot image: the LLDP frame showed an **empty** software revision. Router said TFTP = `0.0.0.0`, so nothing could be downloaded. | Isolated network with the Mac as DHCP and TFTP server, and the firmware files (§5) |
| Phone asked for `term41.default.loads` | It needs a full firmware load | Served the Cisco 9.2(1) SIP files |
| REGISTER to `217.217.253.235:5060`, no answer | Kamailio listens on **5080**, not 5060 | `sipPort` and the line `port` set to 5080 |
| `401` sent, phone never answered it | The phone's `Via` has no `rport`, so Kamailio replied to port 5080 at the NAT's address, where nothing is mapped | `force_rport();` in `request_route` (on the VPS by hand, and now in `scripts/setup-kamailio-phase-a.sh`) |
| Still no answer to the `401` over UDP | The reply did not reach the phone through the home router's NAT | TCP: `transportLayerProtocol` **4** |
| Registers as `Yahaya%20Ahmed`, `401` twice | The line's `<name>` is the **SIP user** in the REGISTER address, not a display name. A full name with a space there made the address differ from the login (`authName`). | `<name>` is the user (`yahaya`); the full name goes in `<displayName>` and `<featureLabel>` (§6) |
| Account not found for the realm | The phone puts the server's **IP** in its URIs (`<user>@217.217.253.235`), so the realm is the IP, not the name | An account for the IP domain, or move the phone to the name (open item) |

Dead ends, so nobody tries them again:
- A TFTP server in **Podman** on macOS: UDP replies from the data port do not
  pass the VM's port forwarding. Run TFTP on the host.
- Changing DHCP option 66 on the router: no such setting.
- The injector: no power.

## 5. Recovering a phone that has no firmware (isolated network)

Needs the Mac's USB Ethernet port, a switch that powers the phone, `dnsmasq`
(`brew install dnsmasq`), and the firmware files in `/private/tftpboot`.
The Mac has **no internet** while this runs.

```bash
# While still online
brew install dnsmasq
sudo cp docs/cisco-7941/firmware/*.sbn docs/cisco-7941/firmware/*.loads /private/tftpboot/
sudo chmod 644 /private/tftpboot/*

# Free UDP 69 for dnsmasq
sudo launchctl unload -w /System/Library/LaunchDaemons/tftp.plist

# Unplug the switch from the router; Mac's USB LAN to the switch. Then:
sudo networksetup -setmanual "USB 10/100/1000 LAN" 192.168.1.1 255.255.255.0
cd /Users/naushada/repo/stun
sudo $(brew --prefix)/sbin/dnsmasq -k -C docs/cisco-7941/dnsmasq-phone.conf
# Power-cycle the phone. The log shows DHCPACK, then the .loads and .sbn files.
# Stop with Ctrl-C (not Ctrl-Z: that only pauses it and keeps the ports).

# Put everything back
sudo networksetup -setdhcp "USB 10/100/1000 LAN"
sudo launchctl load -w /System/Library/LaunchDaemons/tftp.plist
# Plug the switch back into the router.
```

The upgrade takes 5 to 20 minutes and restarts the phone several times. The
screen goes blank between stages. Do not unplug it.

`dnsmasq` only runs while started by hand and has `port=0` (no DNS), so it
does not touch the Mac's normal network.

## 6. Normal setup

TFTP on the Mac uses the built-in `tftpd`:

```bash
docs/cisco-7941/install-config.sh <SIP user>      # asks for the password; needs sudo
sudo launchctl load -w /System/Library/LaunchDaemons/tftp.plist
```

The script fills only the element contents, so the real account never goes back
into the repository copy. Do not copy the repository file by hand and edit it in
place under `/private/tftpboot` with `sed`: a password with `&` or `/` breaks it.

On the phone: **Settings**, then `**#` to unlock (the padlock opens). **Network
Configuration**, **IPv4 Configuration**: **Alternate TFTP** = Yes,
**TFTP Server 1** = the Mac's address. `*` types a dot. Validate, Save. Restart
with Settings, `**#**`. `**#` again locks it. The menu locks again on restart.

The Mac's address must not change (it did, overnight, from `192.168.1.4` to `.3`, and the phone then asked a machine that was gone): give its adapter a fixed lease in the router
(LAN, DHCP, MAC-Based Assignment), or the phone asks a machine that is gone.
A longer-term home for the files is a machine that is always on (the Pi).

### Serving the directory files (trial)

`install-config.sh` writes the directory URL into the config (default: this Mac's address, port 8080). Serve the two
sample files with `text/xml` (Python's default for `.xml` is `application/xml`):

```bash
mkdir -p /tmp/dirsrv && cd /tmp/dirsrv
sed "s/DIRECTORY_HOST/$(ipconfig getifaddr en0)/" ~/repo/stun/docs/cisco-7941/directory-sample.xml > directory.xml
cp ~/repo/stun/docs/cisco-7941/users-sample.xml users.xml
python3 -I -c '
import http.server, socketserver
class H(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".xml": "text/xml"}
socketserver.TCPServer.allow_reuse_address = True
socketserver.TCPServer(("0.0.0.0", 8080), H).serve_forever()'
```

The menu's item holds an address too (`DIRECTORY_HOST` in the sample), so the
`sed` fills it. A change of the Mac's address needs both the config and the menu
file updated.

### A call from the Cisco to the Pi (worked, 2026-12-08)

1. On the Pi, run the client in **serve** mode: `-a control` answers every
   incoming call with `486 Busy Here` (`control_mode.cpp`: "incoming calls are not
   supported yet"); only `serve` auto-answers. `sip-device.lua` has no user name or
   password for `serve`, so use a wrapper that reads the saved login (no secret in
   it) and builds the addresses as control mode does (user in both `from` and
   `registrar`, otherwise the REGISTER is rejected with `401`):

   ```bash
   cat > /tmp/serve.lua <<'EOF'
   local c = dofile("/usr/share/stun/config/sip-device.lua")
   local a = dofile("/var/lib/softphone/account.lua").account
   local server = os.getenv("SIP_SERVER")
   c.from = "sip:" .. a.username .. "@" .. server:match("^[^:]+")
   c.registrar = "sip:" .. a.username .. "@" .. server
   c.username = a.username
   c.password = a.password
   c.account_file = nil
   return c
   EOF
   AUDIO_DEVICE=default SIP_SERVER=217.217.253.235:5080 sip-client -c /tmp/serve.lua -a serve
   ```
   Expect `401 challenge: sending credentials` then `registered (200)`.
2. On the Cisco: Directories, `4`, the entry, **Dial**. The directory entry holds
   the bare user name in `Telephone`; the phone adds the domain.
3. Result: ringing on the Pi, answered by itself, audio both ways, clear. The
   phone's own page `device.statistics.streaming.0`
   (`http://192.168.1.5/CGI/Java/Serviceability?adapter=device.statistics.streaming.0`)
   showed the last call: remote `217.217.253.235/35562` (the media relay), 1238
   packets sent, 1236 received, none lost, MOS 4.5. Use it first when audio is
   missing: packets in both directions mean the network is fine and the fault is a
   handset, a volume or a mute.

### Phone key sequences (quick reference)

Keys: **Settings** is the button with a page and a tick box (bottom right of the
button cluster). The four buttons under the screen are softkeys; their labels are
on the bottom line of the screen.

| To | Press |
|---|---|
| Unlock the settings (padlock opens) | **Settings**, then `**#` |
| Lock them again | **Settings**, then `**#` again (it toggles; a restart also locks) |
| Restart the phone (keeps all settings) | **Settings**, then `**#**` (two stars, hash, two stars) |
| Restart by power | Unplug the PoE cable for 10 s, plug it back in, press nothing |
| Reach the TFTP address | unlock, **Network Configuration**, **IPv4 Configuration**: **Alternate TFTP** = Yes, **TFTP Server 1**, then Validate, Save |
| Type a dot in an address | `*` |
| Factory reset (erases all settings, incl. the TFTP address) | Unplug, hold `#` while plugging in, release when the headset and speaker lights flash, then type `123456789*0#` |
| Read the MAC, load IDs | **Settings**, Model Information (scroll down) |

### Config choices (`SEP002155D6AB60.cnf.xml`)

| Setting | Value | Why |
|---|---|---|
| `callManager` `sipPort`, line `port` | `5080` | Kamailio's port |
| `voipControlPort` | `5060` | The phone's **own** listening port, not the server's |
| `transportLayerProtocol` | `4` = TCP (`2` = UDP) | UDP replies did not get back through the router's NAT. Confirmed by `Contact: …;transport=tcp`. Cisco does not document the values; this is from a capture. |
| line `proxy` | the server's DNS name | The phone **still registers under the server's IP** whatever the names say (see "Domain of the registration" in §9); the name is kept so the config reads right |
| `dialTemplate` | `dialplan.xml` (one rule, `*`, 3 s timeout) | The file must be in the TFTP folder, or the phone logs "TFTP dialplan.xml error". `install-config.sh` copies it |
| line `autoAnswerEnabled` | `0` | Ring and wait for a person (`2` answers by itself on the speaker) |
| codec, DTMF | `g711ulaw`, RFC 2833 (`avt`, payload 101) | |
| time zone, NTP | India Standard Time, `162.159.200.1` | The phone takes an **IP address** here, not a host name. With `pool.ntp.org` its clock stayed at January 2017. With the IP it showed the right date and time (checked 2026-12-07). `sntp 162.159.200.1` from the LAN answers. |
| directory | `<directoryURL>http://<host>:8080/directory.xml</directoryURL>` (child of `<device>`) | Returns a `CiscoIPPhoneMenu`; its item points at a `CiscoIPPhoneDirectory`. The phone adds it as item 4 of Directories. See [DIRECTORY.md](DIRECTORY.md). |

The line block (`sipLines`) has five name fields that look alike:

| Field | Controls | Example |
|---|---|---|
| `<name>` | The SIP user in the REGISTER address (`sip:<name>@domain`). No spaces. Must match the account. | `yahaya` |
| `<authName>` | The login user for digest authentication | `yahaya` |
| `<displayName>` | The caller name others see | `Yahaya Ahmed` |
| `<featureLabel>` | The label on the phone's line | `Yahaya Ahmed` |
| `<contact>` | The contact address | `yahaya` |

Found when a full name in `<name>` made the phone register as `Yahaya%20Ahmed`: the
phone's log showed the address, and Kamailio answered `401` after the second
attempt. The phone's own log is where to read what it sends (§9). Registered
after the change: `REGISTER`, `401`, `REGISTER` with credentials, `200 OK`,
`fullyregistered value=true`.

## 7. Factory reset (when the phone holds someone else's config)

Unplug, then hold `#` while plugging in. Release when the headset and speaker
lights flash. Type `123456789*0#` promptly. It erases all saved settings,
**including the saved TFTP address**. Here it also left the phone without an
application load; if that happens, §5.

## 8. Server side (Kamailio)

- The account lives in the `subscriber` table: `sudo kamctl add <user> '<password>'`
  (domain `in-media.duckdns.org`).
- The phone uses `217.217.253.235` as the domain, so the realm in the `401` is the
  IP. Login needs an account for that domain too:
  `sudo kamctl add <user>@217.217.253.235 '<password>'`.
- **`force_rport();`** must be in `request_route` before the NAT test. Without
  it, clients that do not send `rport` (this phone) never get replies. It is in
  `scripts/setup-kamailio-phase-a.sh`; a server built before that change needs it
  added by hand to `/etc/kamailio/kamailio.cfg`.
- Registered users: `sudo kamctl ul show`.
- **Both domains must be accepted for calls (2026-12-08).** The live
  `kamailio.cfg` first allowed only `in-media.duckdns.org` as the From domain of a
  new call. This phone uses the server **IP** in its URIs (it resolves the name
  and builds addresses from the result: `cmname=… cmIp=217.217.253.235` in its
  log), so its REGISTER was accepted (REGISTER is exempt) but every INVITE got a
  plain `403 Forbidden` with no `407` first. Internet scanners using the IP got the
  same `403`. The fix, in `route[AUTH]` (lines 177 and 182 of the live file), is to
  accept both names; the IP domain still requires a password:

  ```
  if (!is_method("REGISTER") && ($fd != "in-media.duckdns.org" && $fd != "217.217.253.235")) {
  if (is_method("REGISTER") || ($fd == "in-media.duckdns.org" || $fd == "217.217.253.235")) {
  ```
  Back up first, then `kamailio -c -f /etc/kamailio/kamailio.cfg` before
  `systemctl restart kamailio`. `scripts/setup-kamailio-phase-a.sh` still tests
  the IP only, so it does not match the live file (open item below).
- **`auth_db` must use the domain (2026-12-08).** `use_domain` is off by default,
  so the password lookup ignores the `domain` column. With two rows for one user (the
  DNS name and the IP) it could take the wrong one, and a hash made for the other
  realm gave `401` (the Pi registered under the IP, then failed under the DNS name
  once the IP row existed, with both rows correct). Fix in `kamailio.cfg`, next to
  the other `auth_db` settings (back up first, check with `kamailio -c`):

  ```
  modparam("auth_db", "use_domain", 1)
  ```
  A login now needs a `subscriber` row for the domain it uses: a device that talks
  to the server by IP (this Cisco) needs an IP row; a softphone using the DNS name
  needs a DNS row; the same user needs both only if it uses both. The callee's
  domain does not matter: the lookup that finds a registered user ignores the
  domain (`usrloc` `use_domain` is off), so `sip:user@217.217.253.235` reaches a
  user who registered under the DNS name. The enrolment service makes accounts
  under the DNS name only; add an IP row by hand for an IP device
  (`sudo kamctl add <user>@217.217.253.235 '<password>'`).
  To find which rows a user has without printing hashes:
  `SELECT domain, ha1='<hash computed on the device>' AS matches FROM subscriber WHERE username='<user>';`
- A call to a user also needs an account for the **caller's** domain. The Cisco
  (`yahaya@217.217.253.235`) was already there; the Pi's account exists under both
  domains. The `ha1` stored for a domain depends on it: copy the Pi's own hash
  (`printf 'user:realm:password' | md5sum`, computed on the device) or add the
  account again, never copy a row between domains.
- How a capture found it: a `tcpdump` to a file on the VPS
  (`sudo timeout 60 tcpdump -ni any -s0 -w /tmp/sip.pcap 'port 5080'`, then
  `tcpdump -nr … -A | grep -aE "^(INVITE|SIP/2.0 40)|^From:|^To:"`). Kamailio logs
  nothing for `sl_send_reply`, and a piped `tcpdump | grep` showed nothing.
- The log of the phone showed the same call in order: `INVITE`, `407`, `INVITE` with
  credentials, `100`, `200 OK`.

### Where the SIP password lives, and what goes over the wire

The same user and password are stored on the device and on the VPS
(`kamctl add`). On the wire SIP uses **digest**: Kamailio sends a nonce, the
device answers with a hash of user, password and nonce; the password itself is
never sent.

| Place | How it is held | Who can read it |
|---|---|---|
| Mac client | Environment variable `SIP_PASSWORD` (typed with `read -rs`), nothing on disk | Same user and root; not on the command line |
| Pi client | `/var/lib/softphone/account.lua`, mode 600; a random 24-character password made by the enrolment service (not a hash) | Root on the Pi |
| Cisco phone | `SEP002155D6AB60.cnf.xml` in `/private/tftpboot`, mode 644, **plain text**, fetched by plain TFTP at every boot | **Anyone on the LAN** (TFTP has no login) |
| VPS | `subscriber` table, a hash (`ha1`) that depends on the domain: a copy of the row under another domain does not work, add the account again | Root and the database user |
| Enrolled Pi, first time | The server sends the password **once** over HTTPS | Safe only if the device checks the server certificate (**not yet checked**) |

SIP on port 5080 is not encrypted: addresses, the digest and the media can be
seen on the path. A short password can be guessed offline from a captured
digest; use random ones.

To reduce the Cisco exposure: a random password on its account (`kamctl
passwd`, then re-run `install-config.sh`), and tftpd off except at phone start
(`sudo launchctl unload -w /System/Library/LaunchDaemons/tftp.plist`).

## 9. Diagnosing

### Domain of the registration (found 2026-12-12)

After the accounts were re-created under the host name (`use-domain.sh`), the phone
could not register: `REGISTER`, `401`, `REGISTER` with credentials, `401`, repeated
every 2 s, although a hand-made REGISTER with the same password gave `200 OK`.
The capture showed why: the Cisco sends `REGISTER sip:<server IP>`, `From:
<sip:yahaya@<server IP>>` and answers a challenge with `realm="<server IP>"`.
Kamailio takes the realm from the From domain (`auth_check("$fd", ...)`) and a
password is stored with its domain, so `yahaya` under the host name does not match.

The phone keeps sending the IP with `<name>`, `<processNodeName>` and the line
`<proxy>` all set to the host name (tried, with a reset between). **Fix on the
server:** give the Cisco an account under the IP domain too, in addition to the
host-name accounts the apps use:

```bash
read -rsp "Cisco SIP password: " pw; echo
sudo kamctl add yahaya@<server IP> "$pw"; unset pw
sudo mysql kamailio -e "select username, domain from subscriber"
```

Then reset the phone (Settings, then `**#**`): `401`, then `200 OK`. A clean-up that
removes unknown subscribers removes this row; add it again. Other traps met on the
way: the phone sends over **TCP** (a capture with `udp` shows nothing); `35.x`
addresses that connect and reset on port 5080 are internet scanners; a comment
**inside** an element of the config made the phone report an error in the `.cnf.xml`
(comments are safe only before the root element).

Capture on the **VPS**, never on the Mac (the phone is behind a switch):

```bash
sudo tcpdump -ni any -A -s0 'tcp port 5080 and host <your public address>' -c 30
```

| You see | Meaning |
|---|---|
| No packets | Phone is not sending SIP: wrong server, line off, or still booting |
| REGISTER repeated with the same branch and CSeq, `401` sent | The phone is not getting the reply: NAT or `rport` |
| REGISTER, `401`, REGISTER with `Authorization:`, `200 OK` | Registered |
| second REGISTER then `401` or `403` | Wrong password, or no account for the realm in the `401` |
| `bad message (offset: 33)` in the Kamailio log | A message with something odd after the host; capture it |

On the Mac, `tcpdump` sees only TFTP and DHCP (they are sent to or from the Mac):

```bash
sudo tcpdump -ni <interface> 'udp port 69 and host <phone>'
```

macOS's `tftpd` writes no log. The file's last-read time (`ls -lu`) is **not**
reliable: APFS stops updating it once it is newer than the last change. Use the
capture above to see what the phone asks for.

### Test call from a Mac

With the repository's SIP client in the `sofia` image (it asks for the account's
password without echoing it):

```bash
cd /Users/naushada/repo/stun
read -rs "SIP_PASSWORD?password: " && echo && export SIP_PASSWORD
export SIP_SERVER=in-media.duckdns.org:5080 SIP_USER=alice
./scripts/run.sh sip -c sip.lua -a call -t sip:yahaya@217.217.253.235:5080
```

Call the phone at the **IP** domain (the one it registered under), or the lookup
finds no registration. Answer on the phone with the speaker button.

Result on 2026-12-07: `407` (credentials sent), `180 Ringing`, answered about
10 s later with `200 OK` (`PCMU`, relayed by rtpengine on the VPS), 259 packets
sent and 216 received in 5.2 s with none lost, then the phone sent `BYE`. The
recording from the phone (`run-log/sip.wav`) was not silent, so its microphone
path works.

Calling `8`, `1` or `2` from the phone gets `403` (no such account). A call from
the phone needs a numeric account on the server (e.g. `kamctl add 1001@<domain>`).

### The phone's own web pages and logs

The most useful source: the phone keeps its own console logs and shows them on
a small web server. No capture and no login needed, and it works from any
machine on the LAN, because the phone is the one talking.

It is on when the config has `<webAccess>0</webAccess>` (in `vendorConfig`;
`0` means enabled, `1` disabled; the repository copy has it on). It answers on
port 80 only **once the phone's application is running**: while it is booting or
upgrading, nothing listens.

| Page | What it shows |
|---|---|
| `http://<phone>/DeviceInformationX` | One XML line: MAC, name, line number, **App Load ID**, boot load, serial, time |
| `http://<phone>/CGI/Java/Serviceability?adapter=device.statistics.device` | The same as a page, with a menu on the left for Network Configuration, Network Statistics, Ethernet Information, Access, Network, Device Logs, Console Logs, Core Dumps, Status Messages, Debug Display and Streaming Statistics |
| `http://<phone>/CGI/Java/Serviceability?adapter=device.statistics.consolelog` | The list of log files (`/FS/cache/logNN`) |
| `http://<phone>/FS/cache/logNN` | One log file, as text. A **higher number is newer**. A file runs for tens of seconds to a few minutes; the first line gives its start time. |

Only the first three were opened for this bring-up; follow the menu for the
others (the adapter names for status messages and core dumps were not checked).

The clock in the logs is **the phone's own** (here January 2017), not the
real time. Compare times inside the logs, not with a wall clock.

Read them from a terminal and filter:

```bash
curl -s http://<phone>/CGI/Java/Serviceability?adapter=device.statistics.consolelog \
    | grep -oE '/FS/cache/log[0-9]+' | sort -u
curl -s http://<phone>/FS/cache/log88 | grep -E "SIP_MSG|fullyregistered|TCPclosed|regAllFailed"
```

| Line contains | Meaning |
|---|---|
| `SIPCC-SIP_MSG_SEND` / `SIP_MSG_RECV` | A SIP message sent or received, with its method or reply code (`401`, `200 OK`, `403`) |
| `fullyregistered value=true` | The line registered |
| `setLastDeregistrationReason … LastTimeTCPclosed` | The connection to the server was closed under it |
| `regAllFailed()`, `platformResetReq`, `shutdownAck` | The phone gave up on registration and reloaded its SIP stack: a restart you see on the screen |
| `sip_restart`, `lastresetcause2` | A new start of the SIP stack, and the reason code |
| `TFTP: [10]:Error --> File not found` | A file asked for is not on the TFTP server; normal for the `.sgn`, trust-list and `dialplan` files |
| `Config … result code=CONFIG_FILE_NO_CHANGE` | It re-read the config and nothing differed |
| `CUCM in config file: … port=5080` | Which server and port it took from the config |

Example from this bring-up: a restart every few minutes. The logs showed
register, `fullyregistered=true`, then `LastTimeTCPclosed`, `regAllFailed`,
`shutdownAck`, and `sip_restart` again. The hardware was fine (a ping never
failed). It was the connection to Kamailio being closed (see §10).

## 10. Open items

- **The phone restarts its SIP stack every few minutes** (the logs above). Kamailio
  closes idle TCP connections after 120 s by default. Setting
  `tcp_connection_lifetime=3605` in `kamailio.cfg` is the fix being tried. There
  is no `tcp_persistent_flag` parameter in the 6.1 `registrar` module; do not
  use it. A 21 s gap seen once suggests something else may close it too. Status:
  to be confirmed.
- Kamailio answers the phone's `REFER` at registration with `403`; harmless so
  far.

- **Pi boot service (2026-12-08).** The image first flashed had no `softphone.service`.
  The repo now has it in **serve** mode (`config/sip-serve.lua`,
  `softphone-run`, `softphone.env`, commit `c402778`): the Pi registers with its
  saved login and answers calls with nothing typed. The live Pi has the same files
  installed by hand and was tested: registered under the DNS name, a call from the
  Cisco rang, was answered and had clear audio. A **re-flash wipes the saved login**
  (`/var/lib/softphone/account.lua`) and a headless Pi cannot enrol itself yet, so
  save it first and put it back after the flash:
  `ssh root@PI 'cat /var/lib/softphone/account.lua' > ~/.sip/pi-account.lua`
  (`chmod 600`; never in the repo), and after the boot
  `ssh root@PI 'umask 077; mkdir -p /var/lib/softphone; cat > /var/lib/softphone/account.lua; systemctl restart softphone' < ~/.sip/pi-account.lua`.
  The Wi-Fi password is baked at flash time (`yocto/flash-sd.sh --wifi-ssid NAME`).
- `scripts/setup-kamailio-phase-a.sh` accepts only the server IP as the From domain of a call, and the live file only the DNS name until the change above: bring the script in line with the live config (both names) before a rebuild.
- Control mode (`-a control`, used by the screen UI) cannot receive calls; it answers `486`. Incoming calls would need to be added there.
- Check that the enrolment client verifies the server certificate (the
  password crosses the wire once there).
- A **live** list of registered users on the phone: [DIRECTORY.md](DIRECTORY.md) (task 1 done with a hand-made list; tasks 2 to 5 open).
- Calling **from** the phone works to a user name picked from the directory (task 2 of DIRECTORY.md); dialling digits on the keypad to a name is not possible, so non-numeric accounts are reached only through the directory. DTMF is untested.
- **Handset earpiece is silent**, the speaker works and the microphone path carries audio. Reseat both ends of the handset cable, check the headset button is off, then try another cable or handset.
- The phone registers under the IP, so its account must exist under the IP domain
  (§9, "Domain of the registration"). Moving it to the host name did not work with
  any config field tried.
- A fixed address (or a better home) for the TFTP files.
- Optional: uninstall `dnsmasq` from the Mac (`brew uninstall dnsmasq`).
