#!/usr/bin/env bash
# Put a working phone config on the TFTP server: this folder's template with the
# real account filled in. The password is asked for and never stored in the repo.
#   ./install-config.sh <SIP user> [directory host]   (asks for the password)
# The directory host is this Mac's address, where directory.xml is served; it
# defaults to the Mac's current Wi-Fi or Ethernet address.
# Needs sudo, and the built-in tftpd's folder /private/tftpboot.
set -euo pipefail
cd "$(dirname "$0")"

user="${1:?usage: $0 <SIP user> [directory host]}"
host="${2:-$(ipconfig getifaddr en0 || ipconfig getifaddr en11 || true)}"
[ -n "$host" ] || { echo "no address found; give the directory host as the second argument" >&2; exit 1; }
read -rsp "SIP password for $user: " password && echo
dest=/private/tftpboot/SEP002155D6AB60.cnf.xml

# Python does the substitution so that & < > in a password stay valid XML.
SIP_USER="$user" SIP_PASSWORD="$password" DIRECTORY_HOST="$host" python3 -I - <<'PY' | sudo tee "$dest" >/dev/null
import os
from xml.sax.saxutils import escape
text = open("SEP002155D6AB60.cnf.xml", encoding="utf-8").read()
# Only element contents: the comment at the top also names the placeholders.
print(text.replace(">SIP_USER<", ">" + escape(os.environ["SIP_USER"]) + "<")
          .replace(">SIP_PASSWORD<", ">" + escape(os.environ["SIP_PASSWORD"]) + "<")
          .replace("//DIRECTORY_HOST:", "//" + os.environ["DIRECTORY_HOST"] + ":"), end="")
PY
sudo chmod 644 "$dest"
xmllint --noout "$dest" && echo "installed $dest (directory host $host); restart the phone (Settings, then **#**)"
