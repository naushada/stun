# Peer list service

Shows the softphone who is registered on the SIP server.

```text
VPS host                                        container
kamctl ul show ──▶ peerlist.py ──▶ peers.txt ──▶ Caddy (HTTPS + login) ──▶ softphone
```

The container sees only `peers.txt`; it has no access to Kamailio. Status: the
script is tested against sample output, and installed once on an Ubuntu VPS
with a DuckDNS name: certificate obtained, login accepted, list served.

Enrolled devices use `/device/peers.txt` with their own login, checked by
[the enrolment service](../enrol/README.md); the shared login below is for
everything else. The list shows an enrolled device's name.

Limits: everyone with the list login sees every registered user name. A client
that vanishes without unregistering stays listed until its registration expires.

## Get a host name (DuckDNS, free)

1. Sign in at duckdns.org.
2. Under **domains**, type a name and click **add domain**.
3. In the new row, replace **current ip** with the VPS address and click
   **update ip**.
4. Check: `dig +short yourname.duckdns.org` prints the VPS address.

Keep the account token private. A fixed address needs no updater script.

The **domains** table lists each name with its **current ip** and when it last
**changed**. One account holds up to 5 names (the counter beside the heading),
and several may point to the same server. The web server here answers only for
the one in `PEERS_DOMAIN`, so another name needs its own web server rule before
it serves anything. Leave **ipv6** empty unless the server is set up for it.

## Install on the VPS

Needs Python 3, Docker with the Compose plugin, ports 80 and 443 open, and a
host name pointing at the server (for example a free `*.duckdns.org` name).
Copy this directory to the VPS and run, inside it:

```bash
# 1. the script and its timer
sudo install -D -m 755 peerlist.py /usr/local/lib/softphone-peers/peerlist.py
sudo install -m 755 ciscodir.py /usr/local/lib/softphone-peers/ciscodir.py   # only for a Cisco phone's directory
sudo install -m 644 softphone-peers.service softphone-peers.timer /etc/systemd/system/
echo 'PEERS_SIP_SERVER=VPS_IP:5080' | sudo tee /etc/softphone-peers.env
sudo systemctl daemon-reload
sudo systemctl start softphone-peers.service
sudo systemctl enable --now softphone-peers.timer
cat /var/lib/softphone-peers/peers.txt        # who is registered now

# 2. the login: type a long random password, copy the hash it prints
sudo docker run --rm -it caddy:2 caddy hash-password

# 3. settings (keep the single quotes: the hash contains $ signs)
cat > .env <<'END'
PEERS_DOMAIN=yourname.duckdns.org
PEERS_USER=softphone
PEERS_PASSWORD_HASH='paste the hash here'
END
chmod 600 .env

# 4. the web server
sudo docker compose up -d
sudo docker compose logs caddy                 # certificate obtained?
sudo ufw allow 80/tcp && sudo ufw allow 443/tcp   # only if ufw is on
```

Use the address that devices register to as `VPS_IP`.

Docker publishes ports 80 and 443 past `ufw`, so `ufw` rules do not close them:
stop the container to close the service. A changed `.env` needs
`sudo docker compose up -d` again.

Check from another machine (it asks for the password):

```bash
curl -u softphone https://yourname.duckdns.org/peers.txt
```

## Keep the password

The server stores only a hash. On the machine that uses the list, keep the
password in a file only you can read, outside the repository (zsh):

```bash
mkdir -p ~/.sip && chmod 700 ~/.sip
read -rs "P?peer list password: "; echo      # bash: read -rsp 'peer list password: ' P
(umask 077; printf '%s\n' \
  'SOFTPHONE_PEERS_URL=https://yourname.duckdns.org/peers.txt' \
  'SOFTPHONE_PEERS_USER=softphone' \
  "SOFTPHONE_PEERS_PASSWORD=$P" > ~/.sip/peers.env)
unset P
chmod 600 ~/.sip/peers.env
```

Check with it, without the password appearing in the process list (not for a
password containing `"` or `\`):

```bash
printf 'user = "softphone:%s"\n' "$(sed -n 's/^SOFTPHONE_PEERS_PASSWORD=//p' ~/.sip/peers.env)" |
  curl -i -K - https://yourname.duckdns.org/peers.txt
```

Lost it: make a new hash (step 2 above), put it in `.env`, run
`sudo docker compose up -d`.

## What you should see

| Result of the check | Meaning |
|---|---|
| `200` and `sip:bob@VPS_IP:5080 bob` | Working, bob is registered |
| `200` and nothing | Working, nobody is registered: `sudo kamctl ul show` shows `"Records": 0` |
| `401` | Wrong user, password or hash (keep the single quotes in `.env`) |

A client appears within about 20 s of registering and leaves as quickly when it
quits normally.

## On the softphone

```bash
SOFTPHONE_PEERS_URL=https://yourname.duckdns.org/peers.txt
SOFTPHONE_PEERS_USER=softphone
SOFTPHONE_PEERS_PASSWORD=...        # in the device's protected settings file
SOFTPHONE_SELF=sip:alice@VPS_IP:5080   # leaves yourself out
```

## Problems

- `sudo journalctl -u softphone-peers` shows why a list is empty.
- To stop: `sudo docker compose down` and
  `sudo systemctl disable --now softphone-peers.timer`.

## Directory for a Cisco phone

`ciscodir.py` turns `peers.txt` into the XML directory a Cisco 7900-series phone
shows under its Directories button ([the phone's notes](../../docs/cisco-7941/DIRECTORY.md)).
The phone's address in its config is a **menu** (one item); the item opens the
list:

```bash
python3 ciscodir.py --in /var/lib/softphone-peers/peers.txt \
    --out /var/lib/softphone-peers/users.xml \
    --menu-out /var/lib/softphone-peers/directory.xml \
    --menu-url http://yourname.duckdns.org/cisco/users.xml \
    --exclude 1001                       # the phone's own user, left out
```

One entry per registered user; it publishes user names only, never addresses. Bad
or missing input gives an empty directory (exit code 1 for a missing file), never
an error page.

To keep it up to date, set the arguments in `/etc/softphone-peers.env`, and the
refresh (every 15 s) runs it after the list, also when the list failed:

```bash
echo 'CISCO_ARGS=--exclude 1001 --menu-out /var/lib/softphone-peers/directory.xml --menu-url http://yourname.duckdns.org/cisco/users.xml' |
  sudo tee -a /etc/softphone-peers.env
```

The `Caddyfile` serves `/cisco/directory.xml` and `/cisco/users.xml` over plain
**HTTP on port 80** (the phone's client uses no certificate), and nothing else on
port 80 except the redirect to HTTPS. **No login yet**: anyone who knows the
address can read the list of user names. Check:

```bash
curl -i http://yourname.duckdns.org/cisco/users.xml    # 200 and the XML
curl -i http://yourname.duckdns.org/cisco/other        # 308, to HTTPS
```

## Test

```bash
podman build server/peerlist
```
