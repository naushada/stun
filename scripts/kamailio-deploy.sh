#!/usr/bin/env bash
# Install the phase-A (no-DB, no-auth) Kamailio registrar on this host:
# apt repository + package + config + systemd. Run on the VPS as root.
#
# There is no maintained official Kamailio Docker image (kamailio/kamailio-ci
# is frozen at 5.5.2 and has no `latest`), hence the apt route.
#
# Usage:
#   sudo bash scripts/kamailio-deploy.sh [--force]
#
# Without --force, an existing /etc/kamailio/kamailio.cfg that this script did
# not write is left untouched; the new config is saved as kamailio.cfg.new.
set -euo pipefail

force="${1:-}"
cfg=/etc/kamailio/kamailio.cfg
marker="# deploy: kamailio phase A"

if [ "$(id -u)" -ne 0 ]; then
  echo "run as root: sudo bash $0" >&2
  exit 1
fi

# 1. Repository signing key + apt source (Kamailio 6.1, Ubuntu noble).
if [ ! -f /usr/share/keyrings/kamailio.gpg ]; then
  if command -v wget >/dev/null 2>&1; then
    wget -qO- https://deb.kamailio.org/kamailiodebkey.gpg | gpg --dearmor \
      > /usr/share/keyrings/kamailio.gpg
  else
    curl -fsSL https://deb.kamailio.org/kamailiodebkey.gpg | gpg --dearmor \
      > /usr/share/keyrings/kamailio.gpg
  fi
fi
if [ ! -f /etc/apt/sources.list.d/kamailio61.list ]; then
  echo 'deb [signed-by=/usr/share/keyrings/kamailio.gpg] http://deb.kamailio.org/kamailio61 noble main' \
    > /etc/apt/sources.list.d/kamailio61.list
fi

# 2. Package.
apt-get update -q
apt-get install -y kamailio

# 3. Config.
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT
cat > "$tmp" <<'KAMAILIO_CFG'
#!KAMAILIO
# deploy: kamailio phase A — minimal no-auth registrar (in-memory location)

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
KAMAILIO_CFG

if ! kamailio -c -f "$tmp" >/dev/null 2>&1; then
  echo "config validation failed; run: kamailio -c -f $tmp" >&2
  exit 1
fi

if [ -f "$cfg" ] && ! grep -qF "$marker" "$cfg" && [ "$force" != "--force" ]; then
  install -m 0644 "$tmp" "$cfg.new"
  echo "Existing $cfg was not written by this script; left untouched." >&2
  echo "Review $cfg.new, then re-run with --force to install it." >&2
  exit 1
fi

if [ -f "$cfg" ]; then
  cp -a "$cfg" "$cfg.bak"
fi
install -m 0644 "$tmp" "$cfg"

# 4. Service.
systemctl enable --now kamailio
systemctl --no-pager status kamailio | head -5

cat <<'NEXT'

Next:
  sudo journalctl -u kamailio -f          # watch SIP traffic
  sudo ss -lunp | grep 5060               # listening check

Client: set registrar = "sip:alice@VPS_IP" in sip.lua (the user part becomes
the REGISTER To/AoR; Kamailio needs it for save("location")), then
  sip-client -c sip.lua -a register
NEXT
