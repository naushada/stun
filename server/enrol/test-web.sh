#!/bin/sh
# The real Caddy configuration in front of the real service, with a stand-in
# kamctl. Needs podman (or ENGINE=docker); uses no published ports.
set -u
here="$(cd "$(dirname "$0")" && pwd)"
engine="${ENGINE:-podman}"
id="enroltest$$"
work="$(mktemp -d)"
failures=0
cleanup() {
    $engine rm -f "$id-service" "$id-web" >/dev/null 2>&1
    $engine volume rm "$id-run" >/dev/null 2>&1
    rm -rf "$work"
}
trap cleanup EXIT INT TERM
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failures=$((failures + 1)); fi; }

printf '#!/bin/sh\nexit 0\n' > "$work/kamctl"
chmod 755 "$work/kamctl"
mkdir "$work/srv"
echo 'sip:bob@203.0.113.5:5080 bob' > "$work/srv/peers.txt"

$engine volume create "$id-run" >/dev/null
$engine run -d --name "$id-service" --network none -e PYTHONDONTWRITEBYTECODE=1 \
    -v "$here:/app:ro" -v "$here/../peerlist:/peerlist:ro" -v "$work/kamctl:/usr/local/bin/kamctl:ro" -v "$id-run:/run/softphone-enrol" \
    docker.io/library/python:3.12-slim sh -c \
    'exec python3 /app/service.py --domain 203.0.113.5 --file /tmp/devices.lua' >/dev/null || exit 1
code=$($engine exec "$id-service" python3 /app/devices.py --file /tmp/devices.lua \
    add 00000000a1b2c3d4 Kitchen | sed -n 's/^activation code: //p')

hash=$($engine run --rm docker.io/library/caddy:2 caddy hash-password --plaintext throwaway-test-pw)
$engine run -d --name "$id-web" --network none -e PEERS_DOMAIN=:8080 -e PEERS_USER=softphone \
    -e PEERS_PASSWORD_HASH="$hash" -v "$here/../peerlist/Caddyfile:/etc/caddy/Caddyfile:ro" \
    -v "$work/srv:/srv:ro" -v "$id-run:/run/softphone-enrol" docker.io/library/caddy:2 >/dev/null || exit 1
sleep 3

# post PATH BODY [extra header]: prints the status line and the body
post() {
    $engine exec "$id-web" wget -S -q -O - ${3:+--header "$3"} --post-data "$2" \
        "http://127.0.0.1:8080$1" 2>&1
}
get() { $engine exec "$id-web" wget -S -q -O - "$1" 2>&1; }

out=$(post /enrol "{\"serial\":\"00000000a1b2c3d4\",\"code\":\"$code\"}")
check "enrols through the web server" 'echo "$out" | grep -q "200 OK" && echo "$out" | grep -q "\"name\": \"Kitchen\""'
password=$(echo "$out" | sed -n 's/.*"sip_password": "\([a-z0-9]*\)".*/\1/p')
listpw=$(echo "$out" | sed -n 's/.*"list_password": "\([a-z0-9]*\)".*/\1/p')
device="http://00000000a1b2c3d4:$listpw@127.0.0.1:8080/device/peers.txt"
check "the device's own login gets the list" 'out=$(get "$device"); echo "$out" | grep -q "200 OK" && echo "$out" | grep -q "sip:bob@"'
check "no login or a wrong one does not" \
    'get http://127.0.0.1:8080/device/peers.txt | grep -q 401 && get http://00000000a1b2c3d4:wrong@127.0.0.1:8080/device/peers.txt | grep -q 401'
check "the shared login is not a device login" 'get http://softphone:throwaway-test-pw@127.0.0.1:8080/device/peers.txt | grep -q 401'
check "the check itself is not reachable from outside" 'get http://127.0.0.1:8080/auth/list | grep -q 404'
# the list script reads the names from the records the service writes
check "peer list script reads the device name" '$engine exec "$id-service" python3 -c \
    "import sys; sys.path.insert(0, \"/peerlist\"); import peerlist; assert peerlist.device_names(\"/tmp/devices.lua\") == {\"00000000a1b2c3d4\": \"Kitchen\"}"'
out=$(post /confirm "{\"serial\":\"00000000a1b2c3d4\",\"sip_password\":\"$password\"}")
check "confirms" 'echo "$out" | grep -q "200 OK"'
check "the used code is refused" 'post /enrol "{\"serial\":\"00000000a1b2c3d4\",\"code\":\"$code\"}" | grep -q 403'
check "a large body is stopped" '! post /enrol "$(printf "%03000d" 0)" | grep -q "200 OK"'
check "other paths are not forwarded" 'post /enrol/x "{}" | grep -q 404'
check "the peer list still needs its login" 'get http://127.0.0.1:8080/peers.txt | grep -q 401'
check "and is still served" 'get http://softphone:throwaway-test-pw@127.0.0.1:8080/peers.txt | grep -q "sip:bob@"'

$engine exec "$id-service" python3 /app/devices.py --file /tmp/devices.lua \
    --domain 203.0.113.5 revoke 00000000a1b2c3d4 >/dev/null
check "revoking stops the device's list login at once" 'get "$device" | grep -q 401'

# faked addresses must not move a caller to a fresh allowance
for i in 1 2 3 4 5; do
    post /enrol '{"serial":"bbbbbbbb","code":"zzzzzzzzzz"}' "X-Client-Address: 203.0.113.$i" >/dev/null
done
check "a faked address does not dodge the limit" \
    'post /enrol "{\"serial\":\"bbbbbbbb\",\"code\":\"zzzzzzzzzz\"}" "X-Client-Address: 203.0.113.77" | grep -q 429'
$engine logs "$id-service" > "$work/log" 2>&1
check "the service saw the real address" 'grep -q "from 127.0.0.1: refused" "$work/log" && ! grep -q "203\.0\.113\.[0-9]*:" "$work/log"'
check "no code or password in the log" '! grep -qE "$code|$password|$listpw|zzzzzzzzzz" "$work/log"'

$engine restart "$id-service" >/dev/null
sleep 2
check "works after the service restarts" 'post /enrol "{}" | grep -q 403'
$engine stop "$id-service" >/dev/null
check "without the service: an error, and the list still works" \
    'post /enrol "{}" | grep -q 502 && get http://softphone:throwaway-test-pw@127.0.0.1:8080/peers.txt | grep -q "sip:bob@"'

[ $failures -eq 0 ] && echo "enrolment web: all checks passed"
[ $failures -eq 0 ]
