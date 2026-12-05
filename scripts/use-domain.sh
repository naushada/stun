#!/usr/bin/env bash
# Move a server set up with its IP address as the SIP domain to a host name, and
# add the rule that only its own users may call. Keep require-login.sh beside
# this script.
#
#   sudo bash use-domain.sh NAME [peerlist-directory]
#
# It changes the Kamailio, kamctl, enrolment and peer list settings, checks the
# result and keeps each old file as <file>.before-domain. It restarts nothing
# and touches no account: it prints what to do next, and how to undo. The audio
# relay keeps the IP address.
#
#   use-domain.sh --files NAME kamailio.cfg [kamctlrc enrol.env peers.env web.env]
# only edits the files (used by the test).
set -Eeuo pipefail

usage() { echo "usage: sudo bash $0 NAME [peerlist-directory]" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)

valid_name() {
    [[ $1 =~ ^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$ && $1 =~ [A-Za-z]$ ]] ||
        { echo "not a host name: $1" >&2; exit 2; }
}

old_domain() {  # kamailio.cfg
    sed -n 's/^alias="\([^":]*\):[0-9]*"$/\1/p' "$1"
}

set_value() {  # file key value
    local new
    grep -q "^$2=" "$1" || { echo "$1: no $2= line" >&2; return 1; }
    new=$(mktemp)
    sed "s|^$2=.*|$2=$3|" "$1" > "$new"
    cat "$new" > "$1"  # keeps the file's owner and mode
    rm -f "$new"
}

switch_cfg() {  # name file
    local old new
    old=$(old_domain "$2")
    if [ -z "$old" ] || [ "$(echo "$old" | wc -l)" -ne 1 ]; then
        echo "$2: expected one line alias=\"OLD:PORT\"" >&2
        return 1
    fi
    new=$(mktemp)
    sed "s/${old//./\\.}/$1/g" "$2" > "$new"
    cat "$new" > "$2"
    rm -f "$new"
    grep -qF '# only our own users may call' "$2" ||
        bash "$here/require-login.sh" --file "$1" "$2"
}

switch_setting() {  # name file key
    case $3 in
        PEERS_SIP_SERVER)
            local port
            port=$(sed -n 's/^PEERS_SIP_SERVER=.*:\([0-9]*\)$/\1/p' "$2")
            set_value "$2" "$3" "$1:${port:-5080}" ;;
        *) set_value "$2" "$3" "$1" ;;
    esac
}

keys=(SIP_DOMAIN ENROL_SIP_DOMAIN PEERS_SIP_SERVER PEERS_DOMAIN)

if [ "${1:-}" = "--files" ]; then
    [ $# -ge 3 ] || usage
    name=$2
    valid_name "$name"
    switch_cfg "$name" "$3"
    shift 3
    i=0
    for file in "$@"; do
        switch_setting "$name" "$file" "${keys[$i]}"
        i=$((i + 1))
    done
    exit 0
fi

[ $# -ge 1 ] && [ $# -le 2 ] || usage
name=$1
valid_name "$name"
[[ $EUID -eq 0 ]] || { echo "run as root (sudo)" >&2; exit 1; }
cfg=/etc/kamailio/kamailio.cfg
[ -f "$cfg" ] || { echo "no $cfg" >&2; exit 1; }
[ -f "$here/require-login.sh" ] || { echo "require-login.sh is not beside $0" >&2; exit 1; }
getent ahostsv4 "$name" >/dev/null || { echo "$name does not resolve" >&2; exit 1; }
old=$(old_domain "$cfg")
if [ "$old" = "$name" ]; then
    echo "$cfg already uses $name: nothing to do"
    exit 0
fi
peerlist=${2:-$(getent passwd "${SUDO_USER:-root}" | cut -d: -f6)/peerlist}
files=(/etc/kamailio/kamctlrc /etc/softphone-enrol.env /etc/softphone-peers.env "$peerlist/.env")

changed=("$cfg")
restore() {
    local file
    for file in "${changed[@]}"; do cp -p "$file.before-domain" "$file"; done
    echo "failed: the old files are back" >&2
}
cp -p "$cfg" "$cfg.before-domain"
trap restore ERR
switch_cfg "$name" "$cfg"
for i in 0 1 2 3; do
    file=${files[$i]}
    if [ ! -f "$file" ]; then
        echo "no $file: skipped"
        continue
    fi
    cp -p "$file" "$file.before-domain"
    changed+=("$file")
    switch_setting "$name" "$file" "${keys[$i]}"
done
kamailio -c -f "$cfg"
trap - ERR

echo
echo "Changed from $old to $name:"
printf '    %s\n' "${changed[@]}"
cat <<DONE

Nothing is restarted yet. To use the name:
    sudo systemctl restart kamailio
    sudo systemctl try-restart softphone-enrol
    sudo systemctl start softphone-peers.service
    (cd $peerlist && sudo docker compose up -d)

Every account must then be made again: its password is stored with the domain.
List them:
    sudo mysql kamailio -e 'select username, domain from subscriber'
An account you added yourself (type its new password when asked):
    sudo kamctl rm USER@$old
    read -rsp 'New password: ' P; echo; sudo kamctl add USER@$name "\$P"; unset P
An enrolled device (prints a new activation code):
    sudo ENROL_SIP_DOMAIN=$old /usr/local/lib/softphone-enrol/devices.py reopen SERIAL

To undo, before changing any account:
DONE
for file in "${changed[@]}"; do
    echo "    sudo cp -p $file.before-domain $file"
done
echo "    then the four commands above again"
