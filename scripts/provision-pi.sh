#!/usr/bin/env bash
# Copy the softphone's settings from this machine to a Raspberry Pi over SSH.
# See docs/rpi-verification.md. Secrets travel only inside SSH, never on a
# command line, and are never printed.
set -euo pipefail

usage() {
  cat <<USAGE
usage: $0 [options] user@pi

  -s host:port   SIP server (default: SIP_SERVER here, or in device.env)
  -d dir         directory on the Pi, relative to its home (default: softphone-data)
  -f user@oldpi  also move the saved SIP and Wi-Fi logins from an earlier device
  -i             also copy the sofia:latest image (needs sudo without a password on the Pi)
  -n             show what would be written, without connecting
  -h             this help

Settings are read from \$SIP_ENV_DIR (default ~/.sip):
  peers.env    SOFTPHONE_PEERS_URL, _USER, _PASSWORD                   (required)
  device.env   SIP_SERVER, SOFTPHONE_SELF, STUN_SERVER, AUDIO_DEVICE   (optional)
The SIP user name and password are not copied: they are entered on the device.
USAGE
}

die() { echo "$0: $*" >&2; exit 1; }

server="" dir=softphone-data old="" image=0 dry=0
while getopts 's:d:f:inh' option; do
  case "$option" in
    s) server="$OPTARG" ;;
    d) dir="$OPTARG" ;;
    f) old="$OPTARG" ;;
    i) image=1 ;;
    n) dry=1 ;;
    h) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
  esac
done
shift $((OPTIND - 1))
[ $# -eq 1 ] || { usage >&2; exit 2; }
target="$1"
for host in "$target" "$old"; do
  case "$host" in -*|*" "*) die "unusable host name" ;; esac  # ssh would read an option
done
# the directory goes into remote commands: keep it plain
[[ "$dir" =~ ^[A-Za-z0-9_][A-Za-z0-9._/-]*$ && "$dir" != *..* ]] || die "unusable directory '$dir'"

env_dir="${SIP_ENV_DIR:-$HOME/.sip}"

# The value of KEY= in a file, taken literally; the file is never executed.
value() {
  [ -f "$env_dir/$2" ] || return 0
  sed -n "s/^$1=//p" "$env_dir/$2" | tail -n 1 | tr -d '\r'
}

[ -f "$env_dir/peers.env" ] || die "$env_dir/peers.env is missing (see server/peerlist/README.md)"
server="${server:-${SIP_SERVER:-$(value SIP_SERVER device.env)}}"
[[ "$server" =~ ^[A-Za-z0-9.-]+:[0-9]+$ ]] || die "give the SIP server as -s host:port"

settings="SIP_SERVER=$server
SIP_ACCOUNT_FILE=/data/account.lua
SOFTPHONE_SETUP=1"
for key in SOFTPHONE_PEERS_URL SOFTPHONE_PEERS_USER SOFTPHONE_PEERS_PASSWORD; do
  v="$(value "$key" peers.env)"
  [ -n "$v" ] || die "$key is not set in $env_dir/peers.env"
  settings="$settings
$key=$v"
done
for key in SOFTPHONE_SELF STUN_SERVER AUDIO_DEVICE; do
  v="$(value "$key" device.env)"
  if [ -n "$v" ]; then
    settings="$settings
$key=$v"
  fi
done

if [ "$dry" = 1 ]; then
  echo "would write $target:$dir/softphone.env (owner only):"
  printf '%s\n' "$settings" | sed -E 's/(PASSWORD)=.*/\1=********/'
  exit 0
fi

# Write standard input to a file on the Pi that only its user can read; the old
# file stays if the copy breaks off.
put() {
  ssh "$target" "umask 077 && mkdir -p '$dir' && chmod 700 '$dir' &&
    cat > '$dir/$1.new' && mv '$dir/$1.new' '$dir/$1'"
}

printf '%s\n' "$settings" | put softphone.env
echo "wrote $dir/softphone.env"

if [ -n "$old" ]; then
  for file in account.lua wifi.lua; do
    # fetched completely before the new device is touched
    if saved="$(ssh "$old" "cat '$dir/$file' 2>/dev/null || sudo -n cat '$dir/$file'")" && [ -n "$saved" ]; then
      printf '%s\n' "$saved" | put "$file"
      echo "moved $file"
    else
      echo "no $file on $old (or not readable): enter it on the new device"
    fi
  done
fi

if [ "$image" = 1 ]; then
  engine="${ENGINE:-podman}"
  ssh "$target" 'sudo -n true' || die "-i needs sudo without a password on the Pi"
  echo "copying sofia:latest (this takes a while) ..."
  "$engine" save sofia:latest | ssh "$target" 'sudo -n docker load'
fi
