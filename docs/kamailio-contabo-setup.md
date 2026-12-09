# Kamailio on a Contabo VPS — deploy guide

Purpose: run Kamailio as a SIP registrar/proxy on the VPS, in stages, so the
`sip-client` and the softphone in this repo can REGISTER and place calls
against it.

The stages build on each other; the server runs B and C today:

| Phase | What you get | Status |
|-------|--------------|------------------------------|
| A — minimal | Kamailio registrar (no DB, no auth) | first try-out only; any client can register, no password |
| B — auth | MySQL + digest auth (`auth_db`), persistent registrations | in use; the client supports digest |
| C — media | rtpengine relay + NAT handling | in use (calls between devices behind one router) |
| D — TLS | SIPS via Let's Encrypt | later |

**What runs on the server today** is phase B + C plus the services around it
(next section). Phase A below is the smallest way to try the client, not the
live setup.

## What runs on the server today

| Piece | Where | Set up by |
|---|---|---|
| Kamailio 6.1, UDP/TCP **5080**, digest auth, persistent `usrloc`, `force_rport` | VPS, systemd | [`setup-kamailio-phase-a.sh`](../scripts/setup-kamailio-phase-a.sh) |
| Start order and restart on failure | systemd drop-in | [`kamailio-restart-policy.sh`](../scripts/kamailio-restart-policy.sh) |
| rtpengine audio relay, UDP 30000-40000 | VPS | [`add-media-relay.sh`](../scripts/add-media-relay.sh) |
| Only own-domain callers | `kamailio.cfg` | [`require-login.sh`](../scripts/require-login.sh) |
| Host name instead of the IP | config files | [`use-domain.sh`](../scripts/use-domain.sh) |
| Peer list (`/peers.txt`, Cisco directory), Caddy HTTPS on 80/443 | Docker + timer | [server/peerlist](../server/peerlist/README.md) |
| Device enrolment (`/enrol`), `devices.py`, `cleanup.py` | systemd | [server/enrol](../server/enrol/README.md) |

Accounts live in the `subscriber` table of the `kamailio` database
(`sudo mysql kamailio -e 'select username, domain from subscriber'`). A device
that enrols gets its own account and peer-list login; the admin commands are
`devices.py add | list | rename | revoke | reopen`, and `cleanup.py` removes
every account of one domain (a fresh start while testing).

Ports to open: 5080 udp/tcp (SIP), 30000-40000 udp (RTP), 80 and 443 tcp (peer
list, enrolment, certificate). Phase A's 5060 applies only to the minimal config.

Assumptions: Ubuntu 24.04 (`noble`) VPS with a public IPv4 (`VPS_IP` below).

Kamailio is installed from its own apt repository (`deb.kamailio.org`,
`kamailio61` suite), not from Docker. There is no maintained official Kamailio
image: `kamailio/kamailio-ci` is frozen at 5.5.2 and has no `latest` tag, so a
`FROM kamailio/kamailio-ci:latest` build cannot resolve. Docker is used only for
the peer list's web server (Caddy); rtpengine is installed from Ubuntu.

---

## Brand-new server, start to finish (with MySQL)

For an empty Ubuntu 24.04 VPS. The MySQL part is done by
`setup-kamailio-phase-a.sh`; the steps below say what it does, so you can check
each one.

1. **Base and firewall** — optionally `harden-host.sh <admin-user> <public-key> --docker --sip` (key-only SSH, ufw, fail2ban; its `--sip` opens 5060, not 5080, so add `sudo ufw allow 5080/udp`, `5080/tcp` and `443/tcp` yourself). Otherwise [Phase 0](#phase-0--os-base--docker-for-the-peer-list), including Docker (the peer list needs it). Allow 5080 udp/tcp, 30000-40000 udp, 80 and 443 tcp.
2. **Choose the database passwords.** The script ships defaults (`kamailiorw`,
   `kamailioro`). Edit `DB_RW_PASS` and `DB_RO_PASS` at its top before running.
3. **Run the script** (this installs MySQL, Kamailio and the MySQL module):

   ```bash
   scp scripts/setup-kamailio-phase-a.sh VPS_IP:/tmp/
   ssh VPS_IP 'sudo bash /tmp/setup-kamailio-phase-a.sh VPS_IP'
   ```

   In order, it:
   - installs `mysql-server kamailio kamailio-mysql-modules` and starts `mysql`;
   - writes `/etc/kamailio/kamctlrc` (`DBENGINE=MYSQL`, database `kamailio`, a
     read-write user for `usrloc`/`kamctl`, a read-only user for `auth_db`);
   - creates the schema with `kamdbctl create` when no `kamailio` database exists
     (root reaches MySQL over its socket; no root password is needed);
   - writes `kamailio.cfg` (old one kept as `.bak.<time>`), opens the ufw ports if
     ufw is active, runs `kamailio -c` and starts the service.

   It overwrites `kamailio.cfg`, so on a server that is already configured,
   compare first.
4. **Check MySQL and Kamailio:**

   ```bash
   systemctl is-active mysql kamailio
   sudo mysql -e 'show tables from kamailio' | grep -E 'subscriber|location'
   ss -ulnp | grep 5080
   ```
5. **Start order and restarts:** `sudo bash kamailio-restart-policy.sh`, then
   `sudo systemctl restart kamailio`. Without it Kamailio can start before MySQL at
   boot and stay down.
6. **Accounts** (lower case; the domain is the one in `kamctlrc`):

   ```bash
   sudo kamctl add alice '<password>'
   sudo mysql kamailio -e 'select username, domain from subscriber'
   ```

   The password is stored as `ha1` (what `auth_db` checks, see
   [Passwords](#passwords-know-which-column-is-checked)).
7. **Test:** a REGISTER without credentials gets `401`; with the account it gets
   `200`; `sudo kamctl ul show` lists the binding and
   `sudo mysql -e 'select username,contact,expires from kamailio.location'` shows
   it persisted.
8. **Media relay:** `sudo bash add-media-relay.sh VPS_IP`, restart Kamailio.
9. **Only own users:** `sudo bash require-login.sh VPS_IP`, restart Kamailio.
10. **Host name (optional):** do this *before* making real accounts, because
    `use-domain.sh` makes every account be created again.
11. **Peer list and enrolment:** [server/peerlist](../server/peerlist/README.md)
    first, then [server/enrol](../server/enrol/README.md); enrolment creates
    accounts through `kamctl`, so MySQL must already be running.

Back up the database with `sudo mysqldump kamailio > kamailio.sql` (accounts and
registrations). The device records are a separate file,
`/var/lib/softphone-enrol/devices.lua`: back it up too.

---

## Managing devices: reopen, remove

An enrolled device has a record in `/var/lib/softphone-enrol/devices.lua` and a SIP
account named after its serial (`<serial>@VPS_IP`) in the `subscriber` table.
Run these on the server; `ENROL_SIP_DOMAIN` is the domain of the accounts:

```bash
export ENROL_SIP_DOMAIN=VPS_IP
D=/usr/local/lib/softphone-enrol/devices.py
sudo -E $D list                                # serial, state (waiting/active/revoked), name
```

**Reopen** — a device that was reset, reflashed without its saved login, or
recovered:

```bash
sudo -E $D reopen SERIAL                       # prints a new activation code, once
```

This removes the device's old SIP account and registration, then makes a new
single-use code. The device enters the code on its page and gets a new account
and new passwords. A lost code is also replaced this way. Only a hash of the
code is kept, so it cannot be shown again.

**Remove a device** (lost, stolen, retired):

```bash
sudo -E $D revoke SERIAL                       # deletes its account, refuses enrolment
sudo -E $D list                                # state is now "revoked"
```

`revoke` runs `kamctl rm SERIAL@VPS_IP` and `kamctl ul rm SERIAL`, and clears the
record's code and passwords. The device can no longer register, call or read
the peer list. If it prints `The SIP account was NOT removed`, `kamctl` failed:
fix the cause and run `revoke` again.

**Add a new device:** `sudo -E $D add SERIAL "Kitchen"` prints its code.
**Rename:** `sudo -E $D rename SERIAL "Front desk"`.

To remove a hand-made account (not an enrolled device) such as `alice`:

```bash
sudo kamctl rm alice@VPS_IP
sudo kamctl ul rm alice                        # drop its registration now
sudo mysql kamailio -e 'select username, domain from subscriber'
```

To remove every account of a domain, see `cleanup.py` in
[server/enrol](../server/enrol/README.md). The peer list updates by itself; to
refresh it at once: `sudo systemctl start softphone-peers.service`.

On the device's side, a reflashed Pi keeps its login if the account file was
saved first (`yocto/pull-account.sh`, then `flash-sd.sh --account`): no reopen is
needed then.

---

## Phase 0 — OS base (+ Docker for the peer list)

```bash
# 1. Update and install base tooling
sudo apt update && sudo apt upgrade -y
sudo apt install -y ca-certificates wget gpg

# 2. Docker Engine + Compose plugin (needed for the peer list's Caddy container;
#    the rtpengine relay itself is a package, not a container)
sudo install -m 0755 -d /etc/apt/keyrings
curl -fsSL https://download.docker.com/linux/ubuntu/gpg \
  | sudo tee /etc/apt/keyrings/docker.asc > /dev/null
sudo chmod a+r /etc/apt/keyrings/docker.asc
echo \
  "deb [arch=$(dpkg --print-architecture) signed-by=/etc/apt/keyrings/docker.asc] \
  https://download.docker.com/linux/ubuntu \
  $(. /etc/os-release && echo "$VERSION_CODENAME") stable" \
  | sudo tee /etc/apt/sources.list.d/docker.list > /dev/null
sudo apt update
sudo apt install -y docker-ce docker-ce-cli containerd.io \
  docker-buildx-plugin docker-compose-plugin

# 3. Run docker without sudo ($SUDO_USER = the invoking account; plain $USER
#    is "root" for the sudo'd command and would grant the wrong user)
sudo usermod -aG docker "${SUDO_USER:-$USER}"
newgrp docker     # or log out and back in

# 4. Verify
docker --version && docker compose version
```

Firewall: Contabo ships no OS firewall. If you enable `ufw`, allow SSH first,
then the SIP ports (and port 80 before doing phase D):

```bash
sudo ufw allow OpenSSH
sudo ufw allow 5060/udp
sudo ufw allow 5060/tcp
sudo ufw allow 5080/udp          # phases B-C (the live port)
sudo ufw allow 5080/tcp
sudo ufw allow 443/tcp           # peer list, enrolment
sudo ufw allow 5061/tcp          # SIPS (phase D)
sudo ufw allow 80/tcp            # Let's Encrypt HTTP-01 (phase D)
sudo ufw allow 30000:40000/udp   # RTP range (phase C, in use)
sudo ufw enable
sudo ufw status
```

---

## Phase A — minimal registrar (works with the current sip-client)

### Install Kamailio 6.1

```bash
# 1. Repository signing key + apt source
wget -O- https://deb.kamailio.org/kamailiodebkey.gpg \
  | gpg --dearmor | sudo tee /usr/share/keyrings/kamailio.gpg > /dev/null
echo 'deb [signed-by=/usr/share/keyrings/kamailio.gpg] http://deb.kamailio.org/kamailio61 noble main' \
  | sudo tee /etc/apt/sources.list.d/kamailio61.list

# 2. Install
sudo apt update
sudo apt install -y kamailio
kamailio -v | head -1            # expect 6.1.x
```

### Install the config

`scripts/kamailio-deploy.sh` does everything below in one step (copied to the
VPS and run as root; it backs up an existing `/etc/kamailio/kamailio.cfg`):

```bash
scp scripts/kamailio-deploy.sh VPS_IP:/tmp/
ssh VPS_IP 'sudo bash /tmp/kamailio-deploy.sh'
```

Or by hand — `/etc/kamailio/kamailio.cfg`:

```
#!KAMAILIO

listen=udp:0.0.0.0:5060
listen=tcp:0.0.0.0:5060

loadmodule "tm.so"
loadmodule "sl.so"
loadmodule "rr.so"
loadmodule "pv.so"
loadmodule "maxfwd.so"
loadmodule "usrloc.so"
loadmodule "registrar.so"
loadmodule "textops.so"      # is_method(), has_totag()
loadmodule "siputils.so"

# In-memory location — no database. Switch to db_mode 2 in phase B.
modparam("usrloc", "db_mode", 0)

request_route {
    if (!mf_process_maxfwd_header("10")) {
        sl_send_reply("483", "Too Many Hops");
        exit;
    }

    if (is_method("OPTIONS")) {
        sl_send_reply("200", "Keepalive");
        exit;
    }

    if (is_method("REGISTER")) {
        if (!save("location")) {
            sl_reply_error();
        }
        exit;
    }

    if (has_totag()) {
        if (loose_route()) {
            route(RELAY);
        } else {
            if (is_method("ACK")) {
                if (t_check_trans()) { t_relay(); exit; }
                exit;
            }
            sl_send_reply("404", "Not here");
        }
        exit;
    }

    if (is_method("CANCEL")) {
        if (t_check_trans()) t_relay();
        exit;
    }

    record_route();

    if (!lookup("location")) {
        sl_send_reply("404", "User Not Found");
        exit;
    }

    route(RELAY);
    exit;
}

route[RELAY] {
    if (!t_relay()) {
        sl_reply_error();
    }
    exit;
}
```

Validate, then start:

```bash
sudo cp /etc/kamailio/kamailio.cfg /etc/kamailio/kamailio.cfg.orig   # first time
sudo kamailio -c -f /etc/kamailio/kamailio.cfg   # expect "config validation ... OK"
sudo systemctl enable --now kamailio
sudo systemctl status kamailio --no-pager
sudo journalctl -u kamailio -f
```

A missing `textops`/`siputils` module shows up as `command 'is_method' not
found` (or `has_totag`) and Kamailio exits — the module list above is the
minimum.

### Verify from the sip-client

The repo's `sip.lua` takes the server and password from the environment (see
the [README](../README.md#prerequisites-new-installation)): `SIP_SERVER` as `host:port` and
`SIP_PASSWORD`; `SIP_USER` is optional (default `alice`). The client stops
without a password, so give it any value against this no-auth phase-A server:

```bash
printf 'SIP_SERVER=VPS_IP:5060\nSIP_PASSWORD=unused\n' > ~/.sip/alice.env
./scripts/launch.sh alice                  # expect "registered (200)" in its logs
```

`registrar` becomes `sip:alice@VPS_IP:5060`. The user part is required: the
client puts `registrar` verbatim in the REGISTER To header, and Kamailio
derives the AoR from To — a To with no user part (e.g. `sip:203.0.113.5`) makes
`save("location")` fail.

On the server, `journalctl -u kamailio -f` should show the REGISTER and a 200 OK.

---

## Verification log

A phase-A capture (no password, port 5060, before digest auth was added). Captured with `log_level = { sip = "debug" }` in `sip.lua`, client in serve
mode (`./scripts/run.sh sip -a serve`) against Kamailio 6.1.6 on the VPS. The
logger emits one JSON object per line; the `message` field carries the
direction and the full SIP text, with the digest `response` masked. With
`log_hex = true` in the config the exact bytes follow as hex (not masked) —
replay a captured message with:

```bash
jq -r 'select(.message|startswith("SIP IN text="))|.message' client.log |
  head -1 | sed 's/.* hex=//' | xxd -r -p > replay.sip
```

Initial registration:

```json
{"timestamp":"2026-12-02T07:31:05Z","level":"debug","module":"sip","message":"SIP OUT REGISTER target=sip:alice@VPS_IP from=sip:alice@example.com contact=(nua) expires=3600"}
{"timestamp":"2026-12-02T07:31:05Z","level":"debug","module":"sip","message":"SIP IN text=SIP/2.0 200 OK\r\nVia: SIP/2.0/UDP 10.x.x.x:60033;rport=26123;received=CLIENT_IP;branch=z9hG4bKB7cj130Be5BZg\r\nFrom: <sip:alice@example.com>;tag=B70vUy2pUXg0j\r\nTo: <sip:alice@VPS_IP>;tag=bf8638324618dc61059d4c604476fea1.dafd3876\r\nCall-ID: 2ccc5a09-68c5-1240-bcab-fabf6c30c311\r\nCSeq: 1001296367 REGISTER\r\nContact: <sip:CLIENT_IP:27226>;expires=3057\r\nContact: <sip:CLIENT_IP:26123>;expires=3600\r\nServer: kamailio (6.1.6 (x86_64/linux))\r\nContent-Length: 0\r\n\r\n hex=5349502f322e3020323030204f4b0d0a566961..."}
{"timestamp":"2026-12-02T07:31:05Z","level":"notice","module":"sip","message":"registered (200)"}
```

The registrar's view confirms the binding:

```
$ kamcmd ul.dump
AoR: alice
  Contact: sip:CLIENT_IP:26123  expires 3600
  User-Agent: sofia-sip/1.12.11devel
```

Subsequent refreshes appear as further REGISTER responses. Because the client
runs behind the container NAT, each refresh arrives from a new source port, so
the registrar lists several bindings until they expire; running the client
with host networking (or on the VPS itself) keeps one stable contact.
The hex field is truncated above for readability — full captures are in the
client log.

---

## Phase B — digest auth (MySQL + auth_db)

`scripts/setup-kamailio-phase-a.sh` installs this (despite its name): Kamailio
on port 5080 with persistent `usrloc`, digest auth, NAT handling and flood
protection. Its generated config passes `kamailio -c` on 6.1.6. It has **not**
been run end to end on a bare server, and it was rebuilt from parts of the live
server's config, so compare the two before running it on
a configured server: it overwrites `/etc/kamailio/kamailio.cfg` (keeping a
`.bak.<time>` copy). Run on a new server, it also installs MySQL and creates the
database: see [Brand-new server](#brand-new-server-start-to-finish-with-mysql).

```bash
scp scripts/setup-kamailio-phase-a.sh VPS_IP:/tmp/
ssh VPS_IP 'sudo bash /tmp/setup-kamailio-phase-a.sh VPS_IP'
ssh VPS_IP "sudo kamctl add alice '<password>' && sudo kamctl add bob '<password>'"
```

Change the default database passwords at the top of the script before a real
deployment.

The script also sets `force_rport()`, so replies go to the request's source
port, and advertises `VPS_IP:5080` so a router's SIP ALG cannot rewrite it.

### UDP or TCP

Kamailio listens on **both** UDP and TCP 5080, so each client picks its own
transport:

- The repo's `sip-client` and softphone use **UDP** (`local_url` carries
  `;transport=udp`, and the registrar address has no transport parameter).
- The **Cisco 7941 phone uses TCP** (`transportLayerProtocol` 4). Its `Via` has
  no `rport`, so without `force_rport()` Kamailio answered the wrong port and the
  phone never saw the `401`; and even with it, the reply did not get back over
  UDP through the home router's NAT. Details and the capture:
  [cisco-7941/BRINGUP.md](cisco-7941/BRINGUP.md).

Keep both `listen=` lines and open 5080 for udp **and** tcp in every firewall,
or the phone cannot register.

### Start order and restarts

By default Kamailio can start before MySQL at boot and stays down after a few
quick failures. Install the drop-in once:

```bash
sudo bash kamailio-restart-policy.sh          # --remove takes it away
sudo systemctl restart kamailio; ss -ulnp | grep 5080
```

It starts Kamailio after `network-online.target` and `mysql.service`, restarts
it 5 s after a failure and never gives up. It does not cure a config error or a
`listen=` address the server no longer has; the journal says which
(`journalctl -u kamailio -b`).

### Settings that matter, and what breaks without them

| Setting | Why | Symptom if wrong |
|---|---|---|
| `alias="VPS_IP:5080"` (with port) | A client on the server itself (`VPS_IP:5090`) must not count as `myself` | BYE gets `404 Not here` |
| `$fd == "VPS_IP"` in `route[AUTH]` | `from_uri==myself` stops matching a port-less `From` once `alias` has a port | Calls accepted **without a password** |
| `route(AUTH)` below the `has_totag()` block | In-dialog requests must not be challenged; an ACK cannot be | ACK dropped, BYE gets `407` |
| `if (is_method("CANCEL")) return;` | CANCEL cannot be challenged | Cancelled calls keep ringing |
| Lower-case users, same spelling as the URI | `auth_check(…, "1")` compares them case-sensitively | `401`/`407` with a correct password |
| `ufw allow 30000:40000/udp` | RTP/RTCP of a client running on the server | That client receives no media |

In-dialog requests that pass `loose_route()` are relayed without
authentication, as in Kamailio's stock config.

After any change, check all three: a REGISTER without credentials gets `401`, a
call gets `407` and then `200`, and its BYE gets `200`.

```bash
sudo kamailio -c -f /etc/kamailio/kamailio.cfg && sudo systemctl restart kamailio
```

### Running a client on the server

```bash
sudo podman build -t sofia:latest .
sudo podman run --rm --init --name alice --network host \
  -v ~/sip-alice.lua:/app/sip.lua:ro \
  sofia:latest ./build/sip-client -a serve
```

`--init` makes Ctrl-C stop the client. In `sip-alice.lua` set
`local_url = "sip:VPS_IP:5090;transport=udp"`. The file holds a password:
`chmod 600`.

---

## Phase C — media relay (rtpengine)

Without it, audio goes straight between the two devices. That failed here for
two clients behind the same router: the call connected and neither side heard
anything. With the relay, all audio passes through the server; the devices need
no change. The server then carries every call's audio (about 90 kbit/s each way
per party for G.711).

[`scripts/add-media-relay.sh`](../scripts/add-media-relay.sh) installs
`rtpengine` from Ubuntu (user-space relaying) and adds the relay lines to a
configuration written by `setup-kamailio-phase-a.sh`:

```bash
sudo bash add-media-relay.sh VPS_IP
sudo systemctl restart kamailio     # the script prints this, and how to undo
```

The firewall must allow UDP 30000-40000, also in the provider's own firewall if
there is one.

### NAT types: what is handled, and how

Two things cross a NAT: the SIP signalling and the RTP audio. They are handled
differently. A NAT is described by how it **maps** a device's port and how it
**filters** inbound packets:

| NAT type | Mapping | Inbound filter | STUN-learned address valid for the peer? | Direct (no relay) | With the relay |
|---|---|---|---|---|---|
| **Full cone** | same public port for every destination | none: anyone may send to it | yes | works | works |
| **Address-restricted cone** | same public port for every destination | only from IPs the device has sent to | yes | works once both sides have sent | works |
| **Port-restricted cone** | same public port for every destination | only from IP:port pairs the device has sent to | yes | works once both sides have sent | works |
| **Symmetric** | **a new public port per destination** | only from that destination | **no**: the port seen by the STUN server is not the one the peer sees | **fails** | **works** (the relay follows the packets' real source) |
| **Two devices behind one router** | (any) | (any) | the peer's public address is this same router | **fails** unless the router loops packets back (hairpin NAT), which many do not | **works** (tested: a two-minute call, audio both ways) |

Highlights:

- **Cone NATs** (the first three rows) are what most home routers are. The
  client's STUN query on its RTP socket gives a public address that stays valid
  for every peer, and its first outbound RTP packet opens the filter. Direct
  audio works, apart from a possible clipped start (see below).
- **Symmetric NAT** cannot work direct: the port in the SDP is wrong for the
  peer. The relay is the answer, because rtpengine ignores the SDP address and
  sends to wherever the device's packets actually come from.
- **The relay is on in this deployment**, so all five cases are handled by it.
  Only the cases marked *tested* were run on a real call; **symmetric NAT has not
  been tried on a live call**, so the claim for it rests on how rtpengine works,
  not on a capture.
- Without the relay, only the cone rows are supported. There is no TURN fallback
  in the softphone.

How the client and server cooperate:

| Layer | Mechanism | Where |
|---|---|---|
| SIP, reply path | `force_rport()`: replies go to the request's source port, for clients with no `rport` in `Via` (the Cisco 7941) | `kamailio.cfg` |
| SIP, contact | `fix_nated_register()` / `fix_nated_contact()` store and use the public address, not the private one in `Contact` | `kamailio.cfg` |
| SIP, mapping kept open | OPTIONS pings every 25 s to a NAT'd device (`nat_bflag` 6, `sipping_bflag` 7); the Cisco phone is moved to TCP, see [UDP or TCP](#udp-or-tcp) | `kamailio.cfg` |
| SIP, advertised address | `advertise VPS_IP:5080`, so a router's SIP ALG cannot rewrite it | `kamailio.cfg` |
| RTP, learn the public address | STUN query on the RTP socket itself, before the INVITE | `sip-client` |
| RTP, reply to the real source | symmetric RTP in oRTP (replies go where packets come from, not the SDP address) | `sip-client` |
| RTP, relay | rtpengine on the public address, learning each device's real endpoint | server |

Direct audio between cone-NAT devices starts only when each side has sent a
packet, because each device's router admits the peer's packets after the device's
own first outbound one. Both sides do that as soon as they have the other's
endpoint, but the callee's first packets can reach the caller's router before
the 200 OK reaches the caller: the start of the call can be clipped by a
fraction of a second. The same can happen through the relay: it forwards the
callee's first packets to the caller's router before the caller has sent
anything to the relay. This has not been measured.

#### Worked example: what each router's table holds

Example addresses only (documentation ranges). Caller **A** is `192.168.1.10`
behind router A (public `203.0.113.5`); callee **B** is `192.168.2.20` behind
router B (public `198.51.100.7`); the STUN server is `192.0.2.50:19302` and the
relay `192.0.2.10`. A's RTP socket is port 33441, B's is 40010. A router keeps
one entry per flow: *inside address ↔ outside port*, plus the remote addresses
it will accept replies from. An entry is created only by a packet going
**out**; one with no traffic is removed after a time that depends on the router
(typically 30 s to a few minutes).

**Direct audio, cone NAT (port-restricted, the strict case)**

| Step | Packet | Router action | Entry after it |
|---|---|---|---|
| 1 | A's RTP socket → STUN `192.0.2.50:19302` (before the INVITE) | router A creates an entry, picks outside port 50001 | A: `192.168.1.10:33441 ↔ 203.0.113.5:50001`, accepts from `192.0.2.50:19302` |
| 2 | STUN reply tells A its public endpoint | passes (it is a reply) | A puts `c=203.0.113.5 m=50001` in the INVITE |
| 3 | B answers: its RTP socket → STUN | router B creates an entry | B: `192.168.2.20:40010 ↔ 198.51.100.7:60002`, accepts from STUN; B puts `c=198.51.100.7 m=60002` in the 200 OK |
| 4 | **B's first RTP**: `192.168.2.20:40010` → `203.0.113.5:50001` | router B rewrites the source to `198.51.100.7:60002` and adds A to the accepted list | B: now also accepts from `203.0.113.5:50001` |
| 5 | that packet arrives at router A | outside port 50001 exists, but A has not sent to B: **dropped** (a full cone NAT would forward it) | A: unchanged |
| 6 | the 200 OK reaches A, which sends **its first RTP**: `192.168.1.10:33441` → `198.51.100.7:60002` | router A rewrites the source to `203.0.113.5:50001` and adds B to the accepted list | A: now also accepts from `198.51.100.7:60002` |
| 7 | that packet arrives at router B | B accepts from `203.0.113.5:50001`, rewrites the destination to `192.168.2.20:40010`, forwards | B hears A |
| 8 | B's next RTP → `203.0.113.5:50001` | router A now accepts from `198.51.100.7:60002`: forwards to `192.168.1.10:33441` | A hears B |

Step 5 is the clipped start: B's first packets are lost until A has sent one.
From step 8 on, audio flows both ways, and each packet keeps its entry alive.

**Direct audio, symmetric NAT at A**

| Step | Packet | Entry created at router A |
|---|---|---|
| 1 | A → STUN | `192.168.1.10:33441 ↔ 203.0.113.5:50001`, **only for STUN** |
| 2 | A is told `203.0.113.5:50001` and advertises it | |
| 3 | B sends to `203.0.113.5:50001` | no entry for B's address: **dropped** |
| 4 | A sends to B (`198.51.100.7:60002`) | a **new** entry with a **different** port: `192.168.1.10:33441 ↔ 203.0.113.5:50002`, for B only |
| 5 | B receives it from `203.0.113.5:50002`, not `:50001` | B can answer to the source it sees (symmetric RTP), which works if B's NAT is a cone type and B's client does it |

If both sides are symmetric, neither side's advertised port is the one the other
is let through on, and direct audio fails. The softphone does reply to the
source it sees; a third-party phone may not.

**Through the relay (the deployment)**

| Step | Packet | Router A's entry |
|---|---|---|
| 1 | A → STUN, then the INVITE SDP is rewritten to the relay's port P2 | `…33441 ↔ 203.0.113.5:50001`, accepts from STUN |
| 2 | A's first RTP → `192.0.2.10:P2` (from the 200 OK) | the entry (or, behind a symmetric NAT, a new one with another outside port) now accepts from `192.0.2.10:P2` |
| 3 | rtpengine receives it from `203.0.113.5:<outside port>` and notes that as A's real endpoint | |
| 4 | rtpengine sends B's audio from `192.0.2.10:P2` to that endpoint | accepted: it is exactly the address A sent to |

B's side is the same with the relay's other port P1. The relay's own address is
public, so it needs no entry anywhere; each device's router only ever sees
traffic to and from `192.0.2.10`. The outside port the router chose does not
matter, because the relay uses the one it saw, not the one in the SDP. That is
why a symmetric NAT and two devices behind one router both work through it.

### How the relay works with the SDP

Kamailio handles the signalling and never touches audio; `rtpengine` handles
the audio and never sees SIP. They talk over a local control socket
(`udp:127.0.0.1:2223`, the "ng" protocol), and the only thing that passes
between them is the SDP body. Each INVITE, 200 OK and ACK that carries SDP
goes through `rtpengine_manage()`, which asks rtpengine for a rewritten copy.

**How the new SDP reaches each device:** the server does not send a separate
message. It edits the SDP *inside the SIP message it forwards anyway*. Alice's
INVITE is not passed on as it came: the INVITE that reaches Bob carries the
rewritten SDP (this tells Bob where to send). Bob's 200 OK is likewise
rewritten before it reaches Alice (this tells Alice where to send). Alice never
sees the rewritten INVITE, and Bob never sees Alice's real address; each device
only receives the server's address, in the one SIP message addressed to it.

An SDP says where a device wants to *receive* audio (`c=` address, `m=` port).
Without the relay, each side's own address is copied to the other side, so the
devices send audio straight to each other, which fails behind NAT. With the relay,
each side is given the **server's** address and a server port instead:

```
Alice (phone/client)          Kamailio  <──ng──>  rtpengine            Bob
  │ INVITE, SDP: c=A_ip m=A_port │                     │                  │
  │ ───────────────────────────▶ │ offer(SDP) ────────▶│ reserve a port   │
  │                              │ ◀──── SDP: c=VPS_IP m=P1                │
  │                              │ INVITE, SDP: c=VPS_IP m=P1 ───────────▶ │
  │                              │ ◀─────────── 200 OK, SDP: c=B_ip m=B_port
  │                              │ answer(SDP) ───────▶│ reserve a port   │
  │                              │ ◀──── SDP: c=VPS_IP m=P2                │
  │ ◀─ 200 OK, SDP: c=VPS_IP m=P2│                     │                  │
  │ ══ audio ══ A ⇄ VPS_IP:P2 ═══╪═════ rtpengine ═════╪═ VPS_IP:P1 ⇄ B ══│
```

Step by step:

1. **INVITE with SDP (the offer).** `route[RELAY]` calls
   `rtpengine_manage()` just before `t_relay()`. For a request with SDP that is
   an *offer*: Kamailio sends the SDP to rtpengine, which reserves a UDP port
   pair (RTP, RTCP) from 30000-40000, P1, that Bob will send to, and returns the SDP
   with `c=` set to the server's address (`interface` in `rtpengine.conf`) and
   `m=` set to that port. Kamailio replaces the body and forwards the INVITE to
   Bob. Bob only ever sees the server's address.
2. **200 OK with SDP (the answer).** `onreply_route[MANAGE_REPLY]` does the
   same for the reply: rtpengine reserves a second port pair, P2, that Alice will send to, and
   rewrites Bob's SDP, so Alice is told to send to the server too.
3. **ACK (and UPDATE) with SDP** go through the same call, for a late offer or
   a changed session.
4. **Audio.** Alice sends RTP to the server's port P2 (from the 200 OK she
   received), Bob to P1 (from the INVITE he received). rtpengine
   learns each device's real address and port from the packets that arrive on
   its port (rtpengine's default endpoint learning), so a NAT'd device whose
   SDP holds a private address still works, and forwards
   every packet from one leg to the other. Without any audio for 60 s
   (`timeout` in `rtpengine.conf`) the relay for that call ends.
5. **BYE or CANCEL.** `rtpengine_delete()` frees both ports.

`rtpengine_manage()` picks offer, answer or delete by itself from the message
type, which is why the configuration needs only these three places. Flags used:

| Flag | Effect |
|---|---|
| `replace-origin` | rewrites the `o=` line too, so no device address leaks |
| `replace-session-connection` | rewrites the session-level `c=` line |
| `ICE=remove` | strips ICE candidates, so a device cannot negotiate a direct path around the relay |

`rtpengine.conf` has `table = -1`, so packets are copied in user space (no
kernel module), and `interface` must be the server's real public address:
that is the address put into every SDP (see "The audio relay keeps the IP
address" above). The cost is the server's bandwidth.

#### A real call, from the clients' logs

Two excerpts from `log_level = { sip = "debug" }` logs of calls made after the
relay was installed (addresses replaced: `CALLER_IP` and `CALLEE_IP` are the
devices' public addresses, `VPS_IP` the server). They are two different calls,
one seen from each end; the caller's and callee's logs do not hold the same call.

The caller's side of the flow (the server asks for a password first, then the
call goes through):

```
caller                                   Kamailio + rtpengine
  │ INVITE sip:bob@VPS_IP:5080 (SDP) ─────▶│ 407 Proxy Authentication Required
  │ ◀──────────────────────────────────────│
  │ ACK ──────────────────────────────────▶│
  │ INVITE + Proxy-Authorization (SDP) ───▶│ rtpengine offer → INVITE to callee, SDP rewritten
  │                                        │ rtpengine answer ← 200 OK from callee, SDP rewritten
  │ ◀── 200 OK (SDP: c=VPS_IP m=P2) ───────│
  │ ACK  (Route: the server, from Record-Route) ─▶│ → callee
  │ ═══ RTP to VPS_IP:P2 ═════════════════▶│ ═══ RTP from VPS_IP:P1 ═══▶ callee
```

**1. The caller's INVITE leaves with its real address** in the SDP:

```
INVITE sip:bob@VPS_IP:5080 SIP/2.0
Via: SIP/2.0/UDP 10.x.x.x:5090;rport;branch=z9hG4bK…
From: <sip:CALLER@VPS_IP>;tag=…
To: <sip:bob@VPS_IP:5080>
Call-ID: CALL_ID
CSeq: 1001367179 INVITE
Contact: <sip:10.x.x.x:5090;transport=udp>
Proxy-Authorization: Digest username="CALLER",realm="VPS_IP",…,response="***"
Content-Type: application/sdp

v=0
o=- 0 0 IN IP4 CALLER_IP
c=IN IP4 CALLER_IP            <- the caller's own public address
m=audio 33441 RTP/AVP 0
a=rtpmap:0 PCMU/8000
```

**2. The callee receives it rewritten.** `Via` and `Record-Route` now carry the
server, and the SDP points at the server (`o=`, `c=`, and a relay port P1):

```
INVITE sip:CALLEE_PRIVATE:5092;transport=udp SIP/2.0
Record-Route: <sip:SIP_NAME:5080;lr=on;ftag=…>
Via: SIP/2.0/UDP SIP_NAME:5080;branch=z9hG4bK6d51.…
v: SIP/2.0/UDP 10.x.x.x:5090;received=CALLER_IP;rport=32887;branch=…
Call-ID: CALL_ID
Content-Type: application/sdp

v=0
o=- 0 0 IN IP4 VPS_IP         <- was CALLER_IP
c=IN IP4 VPS_IP               <- was CALLER_IP: the callee sends audio here
m=audio 37340 RTP/AVP 0       <- P1, from 30000-40000
a=rtpmap:0 PCMU/8000
a=sendrecv                    <- added by rtpengine
a=rtcp:37341                  <- added by rtpengine
```

**3. The callee answers with its real address** (callee's log):

```
SIP/2.0 200 OK
v=0
o=- 0 0 IN IP4 CALLEE_IP
c=IN IP4 CALLEE_IP
m=audio 32821 RTP/AVP 0
a=rtpmap:0 PCMU/8000
```

**4. The caller receives that 200 OK rewritten** (caller's log). `Contact` is the
callee's real address, unchanged; only the SDP hides it:

```
SIP/2.0 200 OK
Via: SIP/2.0/UDP 10.x.x.x:5090;received=CALLER_IP;rport=32078;branch=…
Record-Route: <sip:VPS_IP:5080;lr=on;ftag=…>
Call-ID: CALL_ID
CSeq: 1001367179 INVITE
Contact: <sip:CALLEE_IP:33082;transport=udp>
Content-Type: application/sdp

v=0
o=- 0 0 IN IP4 VPS_IP         <- was CALLEE_IP
c=IN IP4 VPS_IP               <- was CALLEE_IP: the caller sends audio here
m=audio 31828 RTP/AVP 0       <- P2
a=rtpmap:0 PCMU/8000
a=sendrecv
a=rtcp:31829
```

Compare 1 with 4, and 3 with 2: each device's SDP goes out with its own
address and comes back, in the other's message, with the server's address and a
relay port. The caller's `ACK` is sent to the callee through the `Route` header
that `record_route()` built, so the server stays in the path for the `BYE` too,
which is when `rtpengine_delete()` runs.

To see it on a call: capture the signalling and compare the SDP on each side
(`sudo tcpdump -ni any -A -s0 'port 5080'`: Alice's `c=` line differs from the
one Bob receives), and `sudo tcpdump -ni any 'udp portrange 30000-40000'` shows
the audio arriving from one device and leaving to the other.

Status: tested locally with a real call
([`scripts/test-media-relay.sh`](../scripts/test-media-relay.sh), Kamailio 5.7,
no database or passwords). Installed once on a live Kamailio 6.1 server: a
two-minute call between two clients behind one router then had audio both ways,
with over 99% of packets received.

---

## Only your own users may call

The configuration used to ask for a password only when the caller's `From` was
at this server. A call claiming another domain was forwarded without one; the
local test confirmed it. `setup-kamailio-phase-a.sh` now refuses such calls with
`403`. For a server set up earlier:

```bash
sudo bash require-login.sh VPS_IP   # the domain of the accounts
sudo systemctl restart kamailio     # the script prints this, and how to undo
```

[`scripts/test-require-login.sh`](../scripts/test-require-login.sh) checks it
with real calls; `--before` shows the gap. Clients must use the domain of the
accounts in their own address.

## Use a host name instead of the IP address

Devices set up with a name keep working if the server moves to another address.
Point the name at the server, copy `use-domain.sh` and `require-login.sh` to it,
then:

```bash
sudo bash use-domain.sh SIP_NAME          # second argument: the peer list directory, if not ~/peerlist
```

It changes `kamailio.cfg`, `kamctlrc`, the enrolment and peer list settings and
the web server's name, adds the login rule, and keeps every old file as
`*.before-domain`. It restarts nothing and prints the commands, and how to undo.

- **Every account has to be made again**, because its password is stored with
  the domain. Remove the old one as well: the server looks accounts up by user
  name, so a left-over entry gets in the way.
- **Every client** then uses `SIP_NAME:5080`, and `https://SIP_NAME` for
  activation and the peer list. A client still set to the IP address is refused.
- **The audio relay keeps the IP address** (`rtpengine.conf`): call setup must
  carry a real address. Change it there if the server moves.

[`scripts/test-use-domain.sh`](../scripts/test-use-domain.sh) moves a test
configuration to a name and checks it with real calls (without the audio relay).

---

A logged registration and call, drawn step by step: [sip-call-flow.md](sip-call-flow.md).

---

## Phase D — TLS (SIPS)

1. DNS `A` record for your SIP domain → `VPS_IP`.
2. `sudo ufw allow 80/tcp` (HTTP-01 challenge) and
   `sudo apt install -y certbot`, then
   `sudo certbot certonly --standalone -d sip.example.com`. Without port 80
   open the challenge fails even though ufw looks configured.
3. In `kamailio.cfg`: `loadmodule "tls.so"`, `listen=tls:0.0.0.0:5061`, and point
   `tls` at the cert/key paths (`/etc/letsencrypt/live/sip.example.com/`).
4. Client uses `sips:` URIs and validates the cert.

---

## Full install checklist

- [ ] Ubuntu 24.04, base tooling (`ca-certificates wget gpg`)
- [ ] Docker Engine + Compose v2 (peer list's Caddy)
- [ ] ufw (if enabled): SSH, 5080/udp+tcp (5060 only for phase A, 5061 for D), 80/tcp, 443/tcp, RTP range 30000-40000/udp
- [ ] Kamailio 6.1 from `deb.kamailio.org` + `kamailio.cfg` (phase A: no DB/auth; B: `setup-kamailio-phase-a.sh` does this and the MySQL setup)
- [ ] `kamailio -c` passes; service enabled and listening on 5080 (phase A: 5060) udp/tcp
- [ ] Verify the client registers → `registered (200)` (`./scripts/launch.sh alice`)
- [ ] (B) `mysql-server` + `kamailio-mysql-modules`, `kamdbctl create`, `kamctl add`
- [ ] (B) auth settings in the table above + `username`/`password` in client configs
- [ ] (B) `kamailio-restart-policy.sh`, then `systemctl restart kamailio`
- [ ] (C) `add-media-relay.sh` (rtpengine from Ubuntu, not a container) and UDP 30000-40000
- [ ] `require-login.sh`, and `use-domain.sh` if devices use a host name
- [ ] Peer list and enrolment services ([peerlist](../server/peerlist/README.md), [enrol](../server/enrol/README.md)); ports 80/443
- [ ] (D) DNS A record + certbot + `tls.so` + SIPS

---

## Passwords: know which column is checked

Before changing how passwords are stored, look at what the live server checks:

```bash
sudo grep -nE 'calculate_ha1|password_column' /etc/kamailio/kamailio.cfg
```

| Setting | The server checks |
|---|---|
| `calculate_ha1 0`, `password_column "ha1"` | the hash. Plain-text copies are not needed |
| `calculate_ha1 1`, `password_column "password"` | the plain text. **Clearing it makes every login fail with `401`** |

To stop storing plain text: first change the config to the first row, check it
with `sudo kamailio -c -f /etc/kamailio/kamailio.cfg`, restart Kamailio, and see
a client register. Only then set `STORE_PLAINTEXT_PW=0` in
`/etc/kamailio/kamctlrc` and clear the column.

Set a password without it reaching the shell history (no restart needed):

```bash
read -rsp 'New password: ' P; echo; sudo kamctl passwd alice@VPS_IP "$P"; unset P
```

Do not use `:` in a password: the current `sip-client` cannot log in with one.

