#!/usr/bin/env bash
# Test add-media-relay.sh with a real call: Kamailio and rtpengine in one
# container, two sip-clients in two others. The Kamailio configuration is the
# one from setup-kamailio-phase-a.sh without its database and passwords.
# Needs the sofia:latest image. Run from anywhere:  scripts/test-media-relay.sh
set -euo pipefail
cd "$(dirname "$0")/.."
engine=${ENGINE:-podman}
net=relaytest
server=10.89.77.2
work=$(mktemp -d)
trap '$engine rm -f relay-server relay-bob >/dev/null 2>&1; $engine network rm -f $net >/dev/null 2>&1; rm -rf "$work"' EXIT

$engine build -q -t relay-server - >/dev/null <<'DOCKER'
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        kamailio rtpengine-daemon
DOCKER

sed -n '/^cat > \/etc\/kamailio\/kamailio.cfg <<EOF$/,/^EOF$/p' scripts/setup-kamailio-phase-a.sh |
    sed '1d;$d' |
    sed -e "s/\${SERVER_IP}/$server/g" -e 's/\${SIP_PORT}/5080/g' -e 's/\\\$/$/g' \
        -e 's/"db_mode", 2/"db_mode", 0/' |
    grep -vE 'db_mysql|auth_db|auth\.so|uri_db|db_url|password_column|calculate_ha1' |
    awk '/^route\[AUTH\] \{/ { print "route[AUTH] {\n    return;\n}"; skip = 1 }
         skip && /^}/ { skip = 0; next }  !skip' > "$work/kamailio.cfg"
bash scripts/add-media-relay.sh --files $server "$work/kamailio.cfg" "$work/rtpengine.conf"

client_config() {  # user ip
    cat <<LUA
return { from = "sip:$1@$server", registrar = "sip:$1@$server:5080",
  local_url = "sip:0.0.0.0:5092;transport=udp", media_addr = "$2", stun_enabled = false,
  mic_device = "tone", speaker_device = "null", call_duration_ms = 5000,
  log_level = { sip = "notice" } }
LUA
}
client_config bob 10.89.77.3 > "$work/bob.lua"
client_config alice 10.89.77.4 > "$work/alice.lua"

$engine network create --subnet 10.89.77.0/24 $net >/dev/null
$engine run -d --init --name relay-server --network $net --ip $server -v "$work":/w:ro relay-server \
    sh -c 'rtpengine --config-file=/w/rtpengine.conf --foreground --log-stderr &
           sleep 1; kamailio -c -f /w/kamailio.cfg && exec kamailio -f /w/kamailio.cfg -DD -E' >/dev/null
sleep 4
$engine run -d --init --name relay-bob --network $net --ip 10.89.77.3 -v "$work":/w:ro sofia:latest \
    ./build/sip-client -c /w/bob.lua -a serve >/dev/null
sleep 3
$engine run --rm --init --network $net --ip 10.89.77.4 -v "$work":/w:ro sofia:latest \
    timeout 40 ./build/sip-client -c /w/alice.lua -a call -t sip:bob@$server:5080 >"$work/alice.log" 2>&1 || true
sleep 3
$engine logs relay-bob >"$work/bob.log" 2>&1
$engine logs relay-server >"$work/server.log" 2>&1

failures=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failures=$((failures + 1)); fi; }
check "the new configuration is accepted" 'grep -q "config file ok" "$work/server.log"'
for who in alice bob; do
    check "$who sends its audio to the server" "grep -q 'media stopped.* remote $server:' '$work/$who.log'"
    check "$who receives audio" "grep -qE 'media stopped.* received=[1-9][0-9]+' '$work/$who.log'"
done
if [ $failures -ne 0 ]; then
    tail -n 15 "$work/alice.log" "$work/bob.log"
    grep -iE 'error|rtpengine' "$work/server.log" | tail -n 20
    exit 1
fi
echo "media relay: all checks passed"
