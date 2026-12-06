#!/bin/bash
# Stands in for the SIP client inside the try container: the real client runs on
# the Pi. Passes the launcher's pipes to the relay on the host (pi-relay.py).
# Needs PI_RELAY=host:port and PI_TOKEN. The argument says which program on the
# Pi: "client" (default) or "wifi" (the Wi-Fi helper).
host=${PI_RELAY%:*}
port=${PI_RELAY##*:}
# A background command gets /dev/null as input unless told otherwise.
exec 4<&0
exec 3<>"/dev/tcp/$host/$port" || { echo "cannot reach the relay at $PI_RELAY" >&2; exit 1; }
printf '%s %s\n' "$PI_TOKEN" "${1:-client}" >&3
cat <&3 &
down=$!
cat <&4 >&3 &
up=$!
# When either side ends, end the other, so the launcher sees the client gone.
wait -n
kill "$down" "$up" 2>/dev/null
exit 0
