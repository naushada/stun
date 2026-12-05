#!/bin/sh
# Try an enrolled softphone in a web browser, against a real server.
#
#   softphone/try/run.sh https://yourname.duckdns.org VPS_IP:5080 [serial]
#
# The serial is made up here (default 00000000000000aa): add it on the server
# first. The device's logins are kept in ~/.sip/softphone-<serial>, so later
# runs need no code. There is no microphone: it sends a test tone, and what it
# hears is recorded in that directory as speaker.wav. Ctrl-C stops it.
# SIP_LOG_LEVEL=debug shows every SIP message.
set -e
[ $# -ge 2 ] || { sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 2; }
enrol=$1
sip=$2
serial=${3:-00000000000000aa}
cd "$(dirname "$0")/../.."
engine=${ENGINE:-podman}
state=$HOME/.sip/softphone-$serial
mkdir -p "$state"
chmod 700 "$state"

$engine build -q -t sofia:latest . >/dev/null
$engine build -q -t softphone-ui softphone/ui >/dev/null
$engine build -q -t softphone-try softphone/try >/dev/null
echo "open  http://localhost:6080/vnc.html?autoconnect=true"
exec $engine run --rm --init -p 127.0.0.1:6080:6080 -v "$state":/var/lib/softphone \
    -e SOFTPHONE_ENROL="$enrol" -e SOFTPHONE_SERIAL="$serial" -e SIP_SERVER="$sip" \
    -e SIP_LOG_LEVEL="${SIP_LOG_LEVEL:-notice}" \
    -e MIC_DEVICE=tone -e SPEAKER_DEVICE=wav:/var/lib/softphone/speaker.wav \
    softphone-try
