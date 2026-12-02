#!/usr/bin/env bash
# Scaffold the Kamailio microservice tree on the VPS (phase A from
# docs/kamailio-contabo-setup.md): a no-DB, no-auth registrar that the current
# sip-client can REGISTER against.
#
# Usage:
#   sudo bash scripts/kamailio-deploy.sh [target-dir]   # default /opt/sip
set -euo pipefail

target="${1:-/opt/sip}"

mkdir -p "$target/kamailio"

cat > "$target/kamailio/Dockerfile" <<'DOCKERFILE'
FROM kamailio/kamailio-ci:latest   # pin a version tag once verified
COPY kamailio.cfg /etc/kamailio/kamailio.cfg
EXPOSE 5060/udp 5060/tcp
ENTRYPOINT ["kamailio"]
CMD ["-DD", "-E", "-f", "/etc/kamailio/kamailio.cfg"]
DOCKERFILE

cat > "$target/kamailio/kamailio.cfg" <<'KAMAILIO_CFG'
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

# In-memory location — no database. Switch to db_mode 2 for auth (phase B).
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

cat > "$target/docker-compose.yml" <<'COMPOSE'
services:
  kamailio:
    build: ./kamailio
    container_name: kamailio
    network_mode: host          # advertise the real public IP in Via/Record-Route
    restart: unless-stopped
COMPOSE

echo "Scaffolded Kamailio (phase A) into $target"
echo
echo "Next:"
echo "  cd $target && docker compose up -d --build"
echo "  docker logs -f kamailio"
echo
echo "Client: set registrar = \"sip:VPS_IP\" in sip.lua, then"
echo "  sip-client -c sip.lua -a register"
