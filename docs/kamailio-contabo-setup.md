# Kamailio on a Contabo VPS — deploy guide (microservices)

Purpose: run Kamailio as a SIP registrar/proxy in containers, in stages, so the
`sip-client` in this repo can REGISTER and (later) place calls against it.

Staging matches the client's roadmap:

| Phase | What you get | Needed by the client today? |
|-------|--------------|------------------------------|
| A — minimal | Kamailio registrar (no DB, no auth) | ✅ yes (client has no digest auth yet) |
| B — auth | MariaDB + digest auth (`auth_db`) | later (needs client digest support) |
| C — media | RTPEngine + NAT handling | later (media phase) |
| D — TLS | SIPS via Let's Encrypt | later |

Assumptions: Ubuntu 24.04 VPS, a public IPv4 (`VPS_IP` below), Docker Compose v2
plugin, Kamailio 5.x config syntax.

---

## Phase 0 — OS + Docker

```bash
# 1. Update and install base tooling
sudo apt update && sudo apt upgrade -y
sudo apt install -y ca-certificates curl

# 2. Install Docker Engine + Compose plugin (official repo)
sudo install -m 0755 -d /etc/apt/keyrings
curl -fsSL https://download.docker.com/linux/ubuntu/gpg \
  -o /etc/apt/keyrings/docker.asc
sudo chmod a+r /etc/apt/keyrings/docker.asc
echo \
  "deb [arch=$(dpkg --print-architecture) signed-by=/etc/apt/keyrings/docker.asc] \
  https://download.docker.com/linux/ubuntu \
  $(. /etc/os-release && echo "$VERSION_CODENAME") stable" \
  | sudo tee /etc/apt/sources.list.d/docker.list > /dev/null
sudo apt update
sudo apt install -y docker-ce docker-ce-cli containerd.io \
  docker-buildx-plugin docker-compose-plugin

# 3. Run docker without sudo
sudo usermod -aG docker "$USER" && newgrp docker

# 4. Verify
docker --version && docker compose version
```

Firewall (ufw) — allow SSH first, then the SIP ports:

```bash
sudo ufw allow OpenSSH
sudo ufw allow 5060/udp
sudo ufw allow 5060/tcp
sudo ufw allow 5061/tcp          # SIPS (phase D)
sudo ufw allow 30000:40000/udp   # RTP range (phase C)
sudo ufw enable
sudo ufw status
```

> Contabo ships no OS firewall by default; `ufw` above is the whole firewall.
> Later phases reuse these rules, so open the full set now if you plan to reach
> them.

---

## Phase A — minimal registrar (works with the current sip-client)

Layout on the VPS:

```
/opt/sip/
├── docker-compose.yml
└── kamailio/
    ├── Dockerfile
    └── kamailio.cfg
```

Quick scaffold from the repo (writes the three files above):

```bash
sudo bash scripts/kamailio-deploy.sh            # → /opt/sip (needs sudo for /opt)
sudo bash scripts/kamailio-deploy.sh /opt/sip2  # custom target dir
```

`/opt/sip/kamailio/Dockerfile`:

```dockerfile
# Pin a version tag once you've verified it.
FROM kamailio/kamailio-ci:latest
COPY kamailio.cfg /etc/kamailio/kamailio.cfg
EXPOSE 5060/udp 5060/tcp
ENTRYPOINT ["kamailio"]
CMD ["-DD", "-E", "-f", "/etc/kamailio/kamailio.cfg"]
```

`/opt/sip/kamailio/kamailio.cfg` — minimal no-auth registrar (in-memory location):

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

`/opt/sip/docker-compose.yml`:

```yaml
services:
  kamailio:
    build: ./kamailio
    container_name: kamailio
    network_mode: host          # advertises the real public IP in Via/Contact
    restart: unless-stopped
```

> `network_mode: host` is deliberate: SIP is NAT-sensitive and Kamailio must
> advertise the VPS public IP (not a Docker bridge address) in `Via`/`Record-Route`.
> It also lets UDP keep the true source address. Bridge mode + `advertise=` is the
> alternative if you need stricter isolation.

Bring it up and watch logs:

```bash
cd /opt/sip
docker compose up -d --build
docker logs -f kamailio
```

### Verify from the sip-client

Point the client's `registrar` at the VPS and REGISTER:

```lua
-- sip.lua (client side)
return {
    from      = "sip:alice@example.com",  -- no-auth: domain is not checked
    registrar = "sip:VPS_IP",             -- e.g. sip:203.0.113.5
    local_port = 5090,
}
```

```bash
sip-client -c sip.lua -a register     # expect "registered (200)" in its logs
```

On the server, `docker logs kamailio` should show the REGISTER and a 200 OK.

---

## Phase B — registration auth (MariaDB + auth_db)

Adds digest auth so only known subscribers register. **Requires the sip-client to
implement digest auth first** (not done yet).

Add to `/opt/sip/docker-compose.yml`:

```yaml
  mariadb:
    image: mariadb:11
    container_name: kamailio-db
    restart: unless-stopped
    environment:
      MARIADB_ROOT_PASSWORD: <root-password>
      MARIADB_DATABASE: kamailio
      MARIADB_USER: kamailio
      MARIADB_PASSWORD: <kamailio-password>
    ports:
      - "127.0.0.1:3306:3306"     # loopback only: reachable by Kamailio (host net)
    volumes:
      - kamailio_db:/var/lib/mysql

volumes:
  kamailio_db:
```

Then in `kamailio.cfg`:

```
#!define DBURL "mysql://kamailio:<kamailio-password>@127.0.0.1:3306/kamailio"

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

Initialize the schema and add a subscriber:

```bash
docker exec -it kamailio kamdbctl create      # creates the kamailio tables
docker exec -it kamailio kamctl add alice secret123
```

> `kamctl`/`kamdbctl` read `/etc/kamailio/kamctlrc` (DB engine, host, credentials,
> `SIP_DOMAIN`). Mount your own `kamctlrc` into the container to set these
> consistently with the `DBURL` above.

---

## Phase C — media / NAT (RTPEngine + nathelper)

For RTP to traverse NAT and for calls *back to* NAT'd clients. Needed only once
media matters.

Add:

```yaml
  rtpengine:
    image: sipwise/rtpengine:latest
    container_name: rtpengine
    network_mode: host
    restart: unless-stopped
    command: ["rtpengine", "--interface=0.0.0.0", "--listen-ng=127.0.0.1:2223"]
```

In `kamailio.cfg`: `loadmodule "rtpengine.so"`, `loadmodule "nathelper.so"`,
`fix_nated_register()` in the REGISTER route, and an
`rtpengine_manage()` in the media path (INVITE/200). RTP port range must match
the `30000:40000/udp` ufw rule.

---

## Phase D — TLS (SIPS)

1. DNS `A` record for your SIP domain → `VPS_IP`.
2. Certbot for a Let's Encrypt cert on the VPS.
3. In Kamailio: `loadmodule "tls.so"`, `listen=tls:0.0.0.0:5061`, and point
   `tls` at the cert/key paths (mount them into the container).
4. Client uses `sips:` URIs and validates the cert.

---

## Full install checklist

- [ ] Docker Engine + Compose v2
- [ ] `ufw`: SSH, 5060/udp, 5060/tcp, 5061/tcp, RTP range
- [ ] Kamailio image + `kamailio.cfg` (phase A: no DB/auth)
- [ ] Verify `sip-client ... -a register` → 200 OK
- [ ] (B) MariaDB container + `kamdbctl create` + `kamctl add`
- [ ] (B) `auth`/`auth_db` in config + client digest auth
- [ ] (C) RTPEngine container + `nathelper`/`rtpengine` in config
- [ ] (D) DNS A record + certbot + `tls.so` + SIPS
