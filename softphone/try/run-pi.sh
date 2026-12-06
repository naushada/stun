#!/bin/sh
# Softphone screen on this machine (in a web browser), SIP client on a Raspberry Pi.
#
#   softphone/try/run-pi.sh PI_ADDRESS SIP_SERVER [https://enrolment-server]
#
# The Pi must run the softphone image (sip-client in /usr/bin, ssh as root). The
# screen is shown at http://localhost:6080, the call audio uses the Pi's headset.
# With an enrolment server the screen asks for an activation code, using the
# Pi's own serial number; without, the Pi's saved login is used.
#
#   TRACE=1   print the protocol lines (logins hidden)
#   PI_PORT   port of the relay on this machine (default 7777)
#   SIP_LOG_LEVEL=debug  every SIP message, in this terminal
#
# How it works, and its limits: docs/remote-ui.md. Ctrl-C stops everything.
set -e
[ $# -ge 2 ] || { sed -n '2,15s/^# \{0,1\}//p' "$0"; exit 2; }
pi=$1
sip=$2
enrol=${3:-}
port=${PI_PORT:-7777}
cd "$(dirname "$0")/../.."
engine=${ENGINE:-podman}

ssh_pi() {
    ssh -o ConnectTimeout=8 -o PreferredAuthentications=none,password,keyboard-interactive \
        -o NumberOfPasswordPrompts=0 "root@$pi" "$@"
}

# The serial number is the Pi's own, read from the Pi.
serial=$(ssh_pi 'tr -d "\0" < /proc/device-tree/serial-number') || { echo "cannot reach the Pi at $pi" >&2; exit 1; }
# Own SIP address, so that the peer list leaves it out: the user name of the saved
# login on the Pi (the name only), or the serial number when there is none yet.
user=$(ssh_pi 'sed -n "s/.*\"username\"\] *= *\"\(.*\)\".*/\1/p" /var/lib/softphone/account.lua 2>/dev/null' | head -n 1)
self="sip:${user:-$serial}@$sip"
echo "Pi $pi, serial $serial, own address $self"

# A one-time secret, so that nothing else on the network can use the relay.
token=$(python3 -I -c 'import secrets; print(secrets.token_hex(16))')

$engine build -q -t sofia:latest . >/dev/null
$engine build -q -t softphone-ui softphone/ui >/dev/null
$engine build -q -t softphone-try softphone/try >/dev/null

trace=""; [ -n "$TRACE" ] && trace="--trace"
python3 -I softphone/try/pi-relay.py --port "$port" --token "$token" --pi "$pi" $trace \
    --env "SIP_SERVER=$sip SIP_ACCOUNT_FILE=/var/lib/softphone/account.lua AUDIO_DEVICE=default SIP_LOG_LEVEL=${SIP_LOG_LEVEL:-notice}" &
relay=$!
trap 'kill $relay 2>/dev/null' EXIT INT TERM

opts=""
[ -f "$HOME/.sip/peers.env" ] && opts="--env-file $HOME/.sip/peers.env"
enrol_opts=""
[ -n "$enrol" ] && enrol_opts="-e SOFTPHONE_ENROL=$enrol"

echo "open  http://localhost:6080/vnc.html?autoconnect=true"
# shellcheck disable=SC2086
$engine run --rm --init -p 127.0.0.1:6080:6080 $opts $enrol_opts \
    -e SOFTPHONE_SERIAL="$serial" -e SOFTPHONE_SELF="$self" -e SOFTPHONE_WIFI="/bin/bash /pi-client.sh wifi" -e PI_RELAY="host.containers.internal:$port" -e PI_TOKEN="$token" \
    softphone-try
