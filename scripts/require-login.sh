#!/usr/bin/env bash
# Only this server's own users may call. A configuration from an earlier
# setup-kamailio-phase-a.sh asks for a password only when the caller's "From"
# is at this server, so anyone claiming another domain got through without one.
#
#   sudo bash require-login.sh SERVER_IP
#
# SERVER_IP is the domain of the accounts, as in the configuration. It checks
# the result and keeps the old file as kamailio.cfg.before-login. It does not
# restart Kamailio: it prints the command, and how to undo.
#
#   require-login.sh --file SERVER_IP kamailio.cfg   # only edit (for the test)
set -euo pipefail

usage() { echo "usage: sudo bash $0 SERVER_IP" >&2; exit 2; }

marker='# only our own users may call'

add_rule() {  # domain file
    local cancel='    if (is_method("CANCEL")) return;'
    local auth="    if (is_method(\"REGISTER\") || \$fd == \"$1\") {"
    local line
    for line in "$cancel" "$auth"; do
        if [ "$(grep -cxF "$line" "$2")" != 1 ]; then
            echo "$2: expected exactly one line: $line" >&2
            return 1
        fi
    done
    local new
    new=$(mktemp)
    awk -v after="$cancel" -v marker="$marker" -v domain="$1" '
        { print }
        $0 == after {
            print "    " marker ": a \"From\" elsewhere would skip the password"
            print "    if (!is_method(\"REGISTER\") && $fd != \"" domain "\") {"
            print "        sl_send_reply(\"403\", \"Forbidden\");"
            print "        exit;"
            print "    }"
        }
    ' "$2" > "$new"
    cat "$new" > "$2"  # keeps the file's owner and mode
    rm -f "$new"
}

if [ "${1:-}" = "--file" ]; then
    [ $# -eq 3 ] || usage
    add_rule "$2" "$3"
    exit 0
fi

[ $# -eq 1 ] || usage
[[ $EUID -eq 0 ]] || { echo "run as root (sudo)" >&2; exit 1; }
cfg=/etc/kamailio/kamailio.cfg
[ -f "$cfg" ] || { echo "no $cfg" >&2; exit 1; }
if grep -qF "$marker" "$cfg"; then
    echo "$cfg already has the rule: nothing to do"
    exit 0
fi
cp -p "$cfg" "$cfg.before-login"
add_rule "$1" "$cfg"
if ! kamailio -c -f "$cfg"; then
    cp -p "$cfg.before-login" "$cfg"
    echo "Kamailio rejects the new configuration: the old one is back" >&2
    exit 1
fi

cat <<DONE

Ready. Kamailio still runs the old configuration. To apply the rule:
    sudo systemctl restart kamailio
To undo:
    sudo cp -p $cfg.before-login $cfg && sudo systemctl restart kamailio
DONE
