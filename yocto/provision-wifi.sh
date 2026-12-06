#!/bin/bash
# Send Wi-Fi settings to a running softphone device over SSH.
#
#   ./provision-wifi.sh --ssid MyNetwork [--country IN] <device-address>
#
# The password is asked for without showing it (or taken from WIFI_PSK). The
# device receives only the derived key. Uses the same first-boot service as the
# flash script, so it works the same way: the seed is applied once and removed.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SSID=""; COUNTRY="IN"; HOST=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ssid)    SSID="${2:-}"; shift ;;
        --country) COUNTRY="${2:-}"; shift ;;
        -h|--help) awk 'NR==1{next} /^#/{sub(/^# ?/,""); print; next} {exit}' "$0"; exit 0 ;;
        -*)        echo "unknown option: $1" >&2; exit 1 ;;
        *)         HOST="$1" ;;
    esac
    shift
done
[ -n "$SSID" ] && [ -n "$HOST" ] || { echo "usage: $0 --ssid NAME [--country XX] <device-address>" >&2; exit 1; }

if [ -z "${WIFI_PSK:-}" ]; then
    printf "Wi-Fi password for '%s' (not shown): " "$SSID" >&2
    read -rs WIFI_PSK < /dev/tty
    echo >&2
fi
SEED="$(WIFI_SSID="$SSID" WIFI_PSK="$WIFI_PSK" WIFI_COUNTRY="$COUNTRY" python3 -I "$SCRIPT_DIR/wifi-seed.py")"
unset WIFI_PSK

# The device login is as in the development image (root, empty password).
SSH=(ssh -o ConnectTimeout=8 -o PreferredAuthentications=none,password,keyboard-interactive -o NumberOfPasswordPrompts=0 "root@$HOST")
printf '%s\n' "$SEED" | "${SSH[@]}" 'umask 077; cat > /boot/wifi-seed.conf && systemctl start softphone-wifi-seed.service wpa_supplicant@wlan0.service'
echo "Sent. Check:  ssh root@$HOST 'iw dev wlan0 link; ip -4 -br addr show dev wlan0'"
