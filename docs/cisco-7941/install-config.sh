#!/usr/bin/env bash
# Put a working phone config on the TFTP server: this folder's template with the
# real account filled in. The password is asked for and never stored in the repo.
#   ./install-config.sh <SIP user>            (asks for the password)
# Needs sudo, and the built-in tftpd's folder /private/tftpboot.
set -euo pipefail
cd "$(dirname "$0")"

user="${1:?usage: $0 <SIP user>}"
read -rsp "SIP password for $user: " password && echo
dest=/private/tftpboot/SEP002155D6AB60.cnf.xml

# Python does the substitution so that & < > in a password stay valid XML.
SIP_USER="$user" SIP_PASSWORD="$password" python3 -I - <<'PY' | sudo tee "$dest" >/dev/null
import os
from xml.sax.saxutils import escape
text = open("SEP002155D6AB60.cnf.xml", encoding="utf-8").read()
# Only element contents: the comment at the top also names the placeholders.
print(text.replace(">SIP_USER<", ">" + escape(os.environ["SIP_USER"]) + "<")
          .replace(">SIP_PASSWORD<", ">" + escape(os.environ["SIP_PASSWORD"]) + "<"), end="")
PY
sudo chmod 644 "$dest"
xmllint --noout "$dest" && echo "installed $dest; restart the phone (Settings, then **#**)"
