#!/usr/bin/env bash
# Put a working phone config on the TFTP server: this folder's template with the
# real account filled in. The password is asked for and never stored in the repo.
#   ./install-config.sh <SIP user> [directory URL]   (asks for the password)
# The directory URL is where the phone fetches its Directories menu from, e.g.
#   http://in-media.duckdns.org/cisco/directory.xml     (the server, port 80)
# It defaults to the trial server on this Mac: http://<this Mac's address>:8080/directory.xml
# Needs sudo, and the built-in tftpd's folder /private/tftpboot.
set -euo pipefail
cd "$(dirname "$0")"

user="${1:?usage: $0 <SIP user> [directory URL]}"
if [ -n "${2:-}" ]; then
    url="$2"
else
    host="$(ipconfig getifaddr en0 || ipconfig getifaddr en11 || true)"
    [ -n "$host" ] || { echo "no address found; give the directory URL as the second argument" >&2; exit 1; }
    url="http://$host:8080/directory.xml"
fi
case "$url" in
    http://*[[:space:]\<\>\"]*|http://) echo "not a plain http:// address: $url" >&2; exit 1 ;;
    http://*) ;;
    *) echo "the directory URL must start with http:// (the phone's client does not use https): $url" >&2; exit 1 ;;
esac
read -rsp "SIP password for $user: " password && echo
dest=/private/tftpboot/SEP002155D6AB60.cnf.xml

# Python does the substitution so that & < > in a password stay valid XML.
SIP_USER="$user" SIP_PASSWORD="$password" DIRECTORY_URL="$url" python3 -I - <<'PY' | sudo tee "$dest" >/dev/null
import os
from xml.sax.saxutils import escape
text = open("SEP002155D6AB60.cnf.xml", encoding="utf-8").read()
# Only element contents: the comment at the top also names the placeholders.
print(text.replace(">SIP_USER<", ">" + escape(os.environ["SIP_USER"]) + "<")
          .replace(">SIP_PASSWORD<", ">" + escape(os.environ["SIP_PASSWORD"]) + "<")
          .replace(">DIRECTORY_URL<", ">" + escape(os.environ["DIRECTORY_URL"]) + "<"), end="")
PY
sudo chmod 644 "$dest"
# the config's <dialTemplate>: without this file the phone logs "TFTP dialplan.xml error"
sudo install -m 644 dialplan.xml /private/tftpboot/dialplan.xml
xmllint --noout "$dest" && echo "installed $dest (directory $url); restart the phone (Settings, then **#**)"
