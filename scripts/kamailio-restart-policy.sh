#!/bin/bash
# Make Kamailio start after MySQL and the network at boot, and start again by itself if it fails.
#
#   sudo ./kamailio-restart-policy.sh            # install the drop-in, reload systemd
#   sudo ./kamailio-restart-policy.sh --remove   # take it away again
#
# It is a systemd drop-in (/etc/systemd/system/kamailio.service.d/10-softphone.conf) on top of the
# unit the Kamailio package ships, not a copy of that unit, so a package update keeps working. It
# does not restart Kamailio now: run "systemctl restart kamailio" yourself.
# It cannot cure a config error or a "listen=" address the server no longer has: Kamailio then
# fails every time, and the journal says why (journalctl -u kamailio -b).
#
# DESTDIR (for the tests) puts the file under another root and skips systemctl.
set -euo pipefail
unit_dir="${DESTDIR:-}/etc/systemd/system/kamailio.service.d"
file="$unit_dir/10-softphone.conf"

case "${1:-}" in
    -h|--help) awk 'NR==1{next} /^#/{sub(/^# ?/,""); print; next} {exit}' "$0"; exit 0 ;;
    --remove)
        rm -f "$file"
        rmdir "$unit_dir" 2>/dev/null || true
        [ -n "${DESTDIR:-}" ] || systemctl daemon-reload
        echo "removed $file"
        exit 0 ;;
    "") ;;
    *) echo "usage: $0 [--remove]" >&2; exit 1 ;;
esac

[ -n "${DESTDIR:-}" ] || [ "$(id -u)" -eq 0 ] || { echo "run as root (sudo)" >&2; exit 1; }
mkdir -p "$unit_dir"
cat >"$file" <<'UNIT'
# Added by kamailio-restart-policy.sh: start after the database and the network, keep trying.
[Unit]
After=network-online.target mysql.service
Wants=network-online.target mysql.service
# Never give up for good: without this, five quick failures stop the retries.
StartLimitIntervalSec=0

[Service]
Restart=on-failure
RestartSec=5
UNIT
chmod 0644 "$file"
if [ -z "${DESTDIR:-}" ]; then
    systemctl daemon-reload
    systemctl enable kamailio >/dev/null
    echo "installed $file"
    echo "Now: systemctl restart kamailio; systemctl is-active kamailio; ss -ulnp | grep 5080"
else
    echo "installed $file"
fi
