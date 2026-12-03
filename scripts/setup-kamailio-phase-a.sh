#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# Kamailio Phase A Bootstrap Script (Ubuntu 24.04 + MySQL 8.0)
# - Listens on UDP/TCP 5080 with advertise <SERVER_IP>:5080 (bypasses router SIP ALG)
# - Persistent usrloc (db_mode = 2) in MySQL 8.0
# - Single-contact replacement (max_contacts = 1, save("location", "0x04"))
# - Bidirectional SIP OPTIONS NAT keepalives (nat_bflag=6, sipping_bflag=7 -> cflags=192)
# - In-dialog loose_route + NAT Contact rewriting for INVITE / 200 OK / BYE
# ==============================================================================

SERVER_IP="${1:-$(curl -4 -s ifconfig.me || hostname -I | awk '{print $1}')}"
SIP_PORT="5080"
DB_NAME="kamailio"
DB_RW_USER="kamailio"
DB_RW_PASS="kamailiorw"
DB_RO_USER="kamailioro"
DB_RO_PASS="kamailioro"

if [[ $EUID -ne 0 ]]; then
    echo "ERROR: Please run as root (sudo bash $0 [SERVER_PUBLIC_IP])"
    exit 1
fi

if [[ -z "${SERVER_IP}" ]]; then
    echo "ERROR: Could not detect SERVER_IP. Pass it explicitly: sudo bash $0 <SERVER_PUBLIC_IP>"
    exit 1
fi

echo "==> [1/6] Installing MySQL 8.0, Kamailio, and Kamailio MySQL modules..."
export DEBIAN_FRONTEND=noninteractive
apt-get update -y
apt-get install -y mysql-server kamailio kamailio-mysql-modules

# Ensure required MySQL runtime/data directories exist and service is active
mkdir -p /var/lib/mysql-files /var/log/mysql /var/run/mysqld
chown -R mysql:mysql /var/lib/mysql-files /var/log/mysql /var/run/mysqld
chmod 750 /var/lib/mysql-files
rm -f /etc/mysql/FROZEN
systemctl enable --now mysql

echo "==> [2/6] Configuring /etc/kamailio/kamctlrc..."
cat > /etc/kamailio/kamctlrc <<EOF
SIP_DOMAIN=${SERVER_IP}
DBENGINE=MYSQL
DBHOST=localhost
DBNAME=${DB_NAME}
DBRWUSER="${DB_RW_USER}"
DBRWPW="${DB_RW_PASS}"
DBROUSER="${DB_RO_USER}"
DBROPW="${DB_RO_PASS}"
DBROOTUSER="root"
CHARSET="utf8mb4"
INSTALL_EXTRA_TABLES=yes
INSTALL_PRESENCE_TABLES=yes
INSTALL_DBUID_TABLES=yes
EOF

echo "==> [3/6] Creating Kamailio MySQL database schema (if not already present)..."
if ! mysql -e "USE ${DB_NAME};" >/dev/null 2>&1; then
    printf "\ny\ny\ny\n" | kamdbctl create
else
    echo "    Database '${DB_NAME}' already exists, skipping creation."
fi

echo "==> [4/6] Writing /etc/kamailio/kamailio.cfg..."
if [[ -f /etc/kamailio/kamailio.cfg ]]; then
    cp -a /etc/kamailio/kamailio.cfg "/etc/kamailio/kamailio.cfg.bak.$(date +%s)"
fi

cat > /etc/kamailio/kamailio.cfg <<EOF
#!KAMAILIO
# Kamailio Phase A — NAT-aware Registrar & Proxy (db_mode=2, port ${SIP_PORT})

debug=2
log_stderror=no
log_facility=LOG_LOCAL0
fork=yes
children=4

listen=udp:0.0.0.0:${SIP_PORT} advertise ${SERVER_IP}:${SIP_PORT}
listen=tcp:0.0.0.0:${SIP_PORT} advertise ${SERVER_IP}:${SIP_PORT}
alias="${SERVER_IP}"

loadmodule "db_mysql.so"
loadmodule "jsonrpcs.so"
loadmodule "kex.so"
loadmodule "tm.so"
loadmodule "tmx.so"
loadmodule "sl.so"
loadmodule "rr.so"
loadmodule "pv.so"
loadmodule "maxfwd.so"
loadmodule "usrloc.so"
loadmodule "registrar.so"
loadmodule "textops.so"
loadmodule "siputils.so"
loadmodule "xlog.so"
loadmodule "sanity.so"
loadmodule "nathelper.so"

# --- JSONRPC / kamctl FIFO ---
modparam("jsonrpcs", "transport", 6)
modparam("jsonrpcs", "fifo_name", "/run/kamailio/kamailio_rpc.fifo")

# --- Record-Route ---
modparam("rr", "enable_full_lr", 1)
modparam("rr", "append_fromtag", 1)

# --- User Location (MySQL write-back cache) ---
modparam("usrloc", "db_url", "mysql://${DB_RW_USER}:${DB_RW_PASS}@localhost/${DB_NAME}")
modparam("usrloc", "db_mode", 2)
modparam("usrloc", "timer_interval", 30)
modparam("usrloc", "nat_bflag", 6)

# --- Registrar (Single contact overwrite + NAT received AVP) ---
modparam("registrar", "max_contacts", 1)
modparam("registrar", "received_avp", "\$avp(RECEIVED)")

# --- NAT Helper (Bidirectional SIP OPTIONS keepalives -> cflags=192) ---
modparam("nathelper", "received_avp", "\$avp(RECEIVED)")
modparam("nathelper", "natping_interval", 25)
modparam("nathelper", "ping_nated_only", 1)
modparam("nathelper", "sipping_bflag", 7)
modparam("nathelper", "sipping_from", "sip:pinger@${SERVER_IP}")

request_route {
    if (!mf_process_maxfwd_header("10")) {
        sl_send_reply("483", "Too Many Hops");
        exit;
    }

    if (!sanity_check("17895", "7")) {
        xlog("L_WARN", "Malformed SIP request from \$si:\$sp\n");
        exit;
    }

    # Reply to direct OPTIONS pings aimed at Kamailio itself
    if (is_method("OPTIONS") && uri==myself && \$rU==\$null) {
        sl_send_reply("200", "Keepalive");
        exit;
    }

    # 1. Detect NAT FIRST (flag 19 = private IPv4 in Contact/Via + rport mismatch)
    if (nat_uac_test("19")) {
        if (is_method("REGISTER")) {
            fix_nated_register();
            setbflag(6);
            setbflag(7);
        } else {
            fix_nated_contact();
        }
    }

    # 2. Handle REGISTER (0x04 replaces older contact for same AOR)
    if (is_method("REGISTER")) {
        if (!save("location", "0x04")) {
            sl_reply_error();
        }
        exit;
    }

    # 3. Handle in-dialog requests (ACK, BYE, re-INVITE)
    if (has_totag()) {
        if (loose_route()) {
            if (is_method("BYE|ACK|INVITE")) {
                if (nat_uac_test("19")) {
                    fix_nated_contact();
                }
            }
            route(RELAY);
        } else {
            if (is_method("ACK")) {
                if (t_check_trans()) {
                    route(RELAY);
                }
                exit;
            }
            sl_send_reply("404", "Not here");
        }
        exit;
    }

    # 4. Initial out-of-dialog requests (INVITE, MESSAGE, etc.)
    if (\$rU == \$null) {
        sl_send_reply("484", "Address Incomplete");
        exit;
    }

    record_route();

    if (!lookup("location")) {
        switch (\$rc) {
            case -1:
            case -3:
                sl_send_reply("404", "Not Found");
                exit;
            case -2:
                sl_send_reply("405", "Method Not Allowed");
                exit;
        }
    }

    route(RELAY);
}

route[RELAY] {
    if (is_method("INVITE|BYE|SUBSCRIBE|UPDATE")) {
        if (!t_is_set("onreply_route")) {
            t_on_reply("MANAGE_REPLY");
        }
    }

    if (!t_relay()) {
        sl_reply_error();
    }
    exit;
}

onreply_route[MANAGE_REPLY] {
    if (nat_uac_test("19")) {
        fix_nated_contact();
    }
}
EOF

echo "==> [5/6] Configuring UFW firewall rules (if UFW is active)..."
if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
    ufw allow ${SIP_PORT}/udp
    ufw allow ${SIP_PORT}/tcp
fi

echo "==> [6/6] Validating config and restarting Kamailio..."
kamailio -c -f /etc/kamailio/kamailio.cfg
systemctl enable --now kamailio
systemctl restart kamailio

echo "=============================================================================="
echo "SUCCESS: Kamailio Phase A is running on ${SERVER_IP}:${SIP_PORT} (UDP & TCP)"
echo "Check active registrations: sudo kamctl ul show"
echo "Check MySQL persistence:    sudo mysql -e 'SELECT username,contact,received,cflags,expires FROM kamailio.location;'"
echo "=============================================================================="

