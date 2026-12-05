#!/usr/bin/env bash
# Make call audio pass through this server (rtpengine), so that devices behind
# the same or a difficult router can hear each other. For Ubuntu 24.04 with a
# Kamailio configuration from setup-kamailio-phase-a.sh.
#
#   sudo bash add-media-relay.sh PUBLIC_IP
#
# It installs rtpengine, adds the relay lines to kamailio.cfg and checks the
# result; the old file is kept as kamailio.cfg.before-relay. It does not restart
# Kamailio: it prints the command, and how to undo.
#
#   add-media-relay.sh --files PUBLIC_IP kamailio.cfg rtpengine.conf
# only writes the two files (used by the test).
set -euo pipefail

usage() { echo "usage: sudo bash $0 PUBLIC_IP" >&2; exit 2; }

valid_ip() {
    [[ $1 =~ ^([0-9]{1,3}\.){3}[0-9]{1,3}$ ]] || { echo "not an IPv4 address: $1" >&2; exit 2; }
}

write_rtpengine_conf() {  # ip file
    cat > "$2" <<CONF
[rtpengine]
# -1: relay in user space, no kernel module
table = -1
interface = $1
listen-ng = 127.0.0.1:2223
# the same range the firewall allows
port-min = 30000
port-max = 40000
# end a call's relay after this many seconds without audio
timeout = 60
silent-timeout = 3600
CONF
}

# Insert the relay lines after four lines every such configuration has.
add_to_kamailio() {  # file
    if grep -q rtpengine "$1"; then
        echo "$1 already mentions rtpengine: not changing it" >&2
        return 1
    fi
    local anchor
    for anchor in 'loadmodule "nathelper.so"' 'route[RELAY] {' 'onreply_route[MANAGE_REPLY] {'; do
        if [ "$(grep -cxF "$anchor" "$1")" != 1 ]; then
            echo "$1: expected exactly one line: $anchor" >&2
            return 1
        fi
    done
    local new
    new=$(mktemp)
    awk '
        { print }
        $0 == "loadmodule \"nathelper.so\"" {
            print "loadmodule \"rtpengine.so\""
            print "modparam(\"rtpengine\", \"rtpengine_sock\", \"udp:127.0.0.1:2223\")"
        }
        $0 == "route[RELAY] {" {
            print "    # media relay: call audio goes through rtpengine"
            print "    if (is_method(\"INVITE|UPDATE|ACK\") && has_body(\"application/sdp\")) {"
            print "        rtpengine_manage(\"replace-origin replace-session-connection ICE=remove\");"
            print "    } else if (is_method(\"BYE|CANCEL\")) {"
            print "        rtpengine_delete();"
            print "    }"
        }
        $0 == "onreply_route[MANAGE_REPLY] {" {
            print "    if (has_body(\"application/sdp\")) {"
            print "        rtpengine_manage(\"replace-origin replace-session-connection ICE=remove\");"
            print "    }"
        }
    ' "$1" > "$new"
    cat "$new" > "$1"  # keeps the file's owner and mode
    rm -f "$new"
}

if [ "${1:-}" = "--files" ]; then
    [ $# -eq 4 ] || usage
    valid_ip "$2"
    add_to_kamailio "$3"
    write_rtpengine_conf "$2" "$4"
    exit 0
fi

[ $# -eq 1 ] || usage
valid_ip "$1"
[[ $EUID -eq 0 ]] || { echo "run as root (sudo)" >&2; exit 1; }
cfg=/etc/kamailio/kamailio.cfg
[ -f "$cfg" ] || { echo "no $cfg" >&2; exit 1; }

echo "==> installing rtpengine"
DEBIAN_FRONTEND=noninteractive apt-get install -y rtpengine-daemon
write_rtpengine_conf "$1" /etc/rtpengine/rtpengine.conf
systemctl enable rtpengine-daemon
systemctl restart rtpengine-daemon
sleep 2
systemctl is-active rtpengine-daemon

echo "==> adding the relay to $cfg"
cp -p "$cfg" "$cfg.before-relay"
add_to_kamailio "$cfg"
if ! kamailio -c -f "$cfg"; then
    cp -p "$cfg.before-relay" "$cfg"
    echo "Kamailio rejects the new configuration: the old one is back" >&2
    exit 1
fi

cat <<DONE

Ready. Kamailio still runs the old configuration. To use the relay:
    sudo systemctl restart kamailio
To undo:
    sudo cp -p $cfg.before-relay $cfg && sudo systemctl restart kamailio
    sudo systemctl disable --now rtpengine-daemon
DONE
