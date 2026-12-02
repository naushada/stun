# Kamailio on a Contabo VPS — deploy guide

Purpose: run Kamailio as a SIP registrar/proxy on the VPS, in stages, so the
`sip-client` in this repo can REGISTER and (later) place calls against it.

Staging matches the client's roadmap:

| Phase | What you get | Needed by the client today? |
|-------|--------------|------------------------------|
| A — minimal | Kamailio registrar (no DB, no auth) | ✅ yes (client has no digest auth yet) |
| B — auth | MariaDB + digest auth (`auth_db`) | later (needs client digest support) |
| C — media | RTPEngine + NAT handling | later (media phase) |
| D — TLS | SIPS via Let's Encrypt | later |

Assumptions: Ubuntu 24.04 (`noble`) VPS with a public IPv4 (`VPS_IP` below).

Kamailio is installed from its own apt repository (`deb.kamailio.org`,
`kamailio61` suite), not from Docker. There is no maintained official Kamailio
image: `kamailio/kamailio-ci` is frozen at 5.5.2 and has no `latest` tag, so a
`FROM kamailio/kamailio-ci:latest` build cannot resolve. Docker is used only for
RTPEngine in phase C.

---

## Phase 0 — OS base (+ Docker for phase C)

```bash
# 1. Update and install base tooling
sudo apt update && sudo apt upgrade -y
sudo apt install -y ca-certificates wget gpg

# 2. Docker Engine + Compose plugin (phase C only — skip if not using RTPEngine)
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
sudo ufw allow 5061/tcp          # SIPS (phase D)
sudo ufw allow 80/tcp            # Let's Encrypt HTTP-01 (phase D)
sudo ufw allow 30000:40000/udp   # RTP range (phase C)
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

Point the client's `registrar` at the VPS and REGISTER:

```lua
-- sip.lua (client side)
return {
    from      = "sip:alice@example.com",  -- no-auth: domain is not checked
    -- The user part is required: the client puts `registrar` verbatim in the
    -- REGISTER To header, and Kamailio derives the AoR from To — a To with no
    -- user part (e.g. "sip:203.0.113.5") makes save("location") fail.
    registrar = "sip:alice@VPS_IP",       -- e.g. sip:alice@203.0.113.5
    local_port = 5090,
}
```

```bash
sip-client -c sip.lua -a register     # expect "registered (200)" in its logs
```

On the server, `journalctl -u kamailio -f` should show the REGISTER and a 200 OK.

---

## Phase B — registration auth (MariaDB + auth_db)

Adds digest auth so only known subscribers register. **Requires the sip-client to
implement digest auth first** (not done yet).

Install the DB and the MySQL modules, then create the database and user:

```bash
sudo apt install -y mariadb-server kamailio-mysql-modules
sudo mariadb -e "CREATE DATABASE kamailio;
  CREATE USER 'kamailio'@'localhost' IDENTIFIED BY '<kamailio-password>';
  GRANT ALL ON kamailio.* TO 'kamailio'@'localhost';"
```

`/etc/kamailio/kamctlrc` — uncomment and set:

```
DBENGINE=MYSQL
DBHOST=localhost
DBNAME=kamailio
DBRWUSER=kamailio
DBRWPW="<kamailio-password>"
SIP_DOMAIN=example.com
```

Create the schema and a subscriber (`kamdbctl` connects as DB root, so run it
with sudo to use MariaDB's unix_socket auth):

```bash
sudo kamdbctl create
sudo kamctl add alice secret123
```

Then in `kamailio.cfg`:

```
#!define DBURL "mysql://kamailio:<kamailio-password>@localhost/kamailio"

loadmodule "db_mysql.so"
loadmodule "auth.so"
loadmodule "auth_db.so"

modparam("usrloc", "db_url", DBURL)
modparam("usrloc", "db_mode", 2)
modparam("auth_db", "db_url", DBURL)
modparam("auth_db", "calculate_ha1", 1)
modparam("auth_db", "password_column", "password")
```

And gate REGISTER on auth:

```
    if (is_method("REGISTER")) {
        if (!auth_check("$fd", "subscriber", "1")) {
            auth_challenge("$fd", "0");
            exit;
        }
        if (!save("location")) sl_reply_error();
        exit;
    }
```

Re-validate and restart (`kamailio -c`, `systemctl restart kamailio`).

---

## Phase C — media / NAT (RTPEngine + nathelper)

For RTP to traverse NAT and for calls *back to* NAT'd clients. Needed only once
media matters. RTPEngine runs in Docker (still maintained) on host networking.

`/opt/rtpengine/docker-compose.yml`:

```yaml
services:
  rtpengine:
    image: sipwise/rtpengine:latest
    container_name: rtpengine
    network_mode: host
    restart: unless-stopped
    # $VPS_IP must be the public address: rtpengine puts it in SDP c=/m= lines.
    # Pin the port range so it matches the ufw rule above (both default to
    # 30000-40000 today, but pinning keeps the two in sync if either changes).
    command: ["rtpengine", "--interface=$VPS_IP", "--listen-ng=127.0.0.1:2223",
              "--port-min=30000", "--port-max=40000"]
```

```bash
cd /opt/rtpengine && docker compose up -d
```

In `kamailio.cfg`: `loadmodule "rtpengine.so"`, `loadmodule "nathelper.so"`,
`fix_nated_register()` in the REGISTER route, and an `rtpengine_manage()` in the
media path (INVITE/200). `rtpengine.so` talks to `udp:127.0.0.1:2223` by default,
which matches `--listen-ng`. The RTP port range must match the
`30000:40000/udp` ufw rule.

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
- [ ] (C) Docker Engine + Compose v2
- [ ] ufw (if enabled): SSH, 5060/udp, 5060/tcp, 5061/tcp, 80/tcp, RTP range
- [ ] Kamailio 6.1 from `deb.kamailio.org` + `kamailio.cfg` (phase A: no DB/auth)
- [ ] `kamailio -c` passes; service enabled and listening on 5060 udp/tcp
- [ ] Verify `sip-client ... -a register` → 200 OK
- [ ] (B) `mariadb-server` + `kamailio-mysql-modules`, `kamdbctl create`, `kamctl add`
- [ ] (B) `auth`/`auth_db` in config + client digest auth
- [ ] (C) RTPEngine container + `nathelper`/`rtpengine` in config
- [ ] (D) DNS A record + certbot + `tls.so` + SIPS
