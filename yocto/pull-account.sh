#!/bin/bash
# Copy the login of a running softphone device to a file on this computer, to put it back with
#   ./flash-sd.sh --account FILE /dev/diskN
# after a reflash, so that the device does not need its activation code again.
#
#   ./pull-account.sh <device-address> FILE
#
# The file holds the device's passwords: it is made readable by you only, refused if it exists,
# checked before it is kept, and must stay out of the repository and out of any shared folder.
# It works only while the device is still registered on the server: do NOT run
# "devices.py reopen" for it (that removes the SIP account and the saved login stops working).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
case "${1:-}" in -h|--help) awk 'NR==1{next} /^#/{sub(/^# ?/,""); print; next} {exit}' "$0"; exit 0 ;; esac
HOST="${1:-}"; FILE="${2:-}"
[ -n "$HOST" ] && [ -n "$FILE" ] || { echo "usage: $0 <device-address> FILE" >&2; exit 1; }
[ ! -e "$FILE" ] || { echo "$FILE exists: choose another name (it is not overwritten)" >&2; exit 1; }
case "$(cd "$(dirname "$FILE")" && pwd)/" in
    "$(cd "$SCRIPT_DIR/.." && pwd)"/*) echo "refusing to save a login inside the repository: choose a path elsewhere" >&2; exit 1 ;;
esac

SSH=(ssh -o ConnectTimeout=8 -o PreferredAuthentications=none,password,keyboard-interactive -o NumberOfPasswordPrompts=0 "root@$HOST")
umask 077
if ! "${SSH[@]}" 'cat /var/lib/softphone/account.lua' > "$FILE"; then
    rm -f "$FILE"; echo "could not read the login from the device" >&2; exit 1
fi
if ! python3 -I "$SCRIPT_DIR/account-seed.py" "$FILE" >/dev/null; then
    rm -f "$FILE"; echo "what the device sent is not a usable login: nothing kept" >&2; exit 1
fi
chmod 600 "$FILE"
echo "Saved $FILE (device name: $(python3 -I "$SCRIPT_DIR/account-seed.py" --name "$FILE"))."
echo "Put it on a card:  ./flash-sd.sh --account $FILE /dev/diskN"
