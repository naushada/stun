#!/usr/bin/env bash
# Test require-login.sh with real calls: a stranger with no account, and a user
# with one. The Kamailio configuration is the one from setup-kamailio-phase-a.sh
# with a text-file database in place of MySQL. Needs the sofia:latest image.
#
#   scripts/test-require-login.sh            # with the rule added: must refuse
#   scripts/test-require-login.sh --before   # without it: shows the gap
set -euo pipefail
cd "$(dirname "$0")/.."
engine=${ENGINE:-podman}
before=${1:-}
net=logintest
server=10.89.78.2
work=$(mktemp -d)
trap '$engine rm -f login-server login-bob >/dev/null 2>&1; $engine network rm -f $net >/dev/null 2>&1; rm -rf "$work"' EXIT

$engine build -q -t relay-server - >/dev/null <<'DOCKER'
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        kamailio rtpengine-daemon
DOCKER

sed -n '/^cat > \/etc\/kamailio\/kamailio.cfg <<EOF$/,/^EOF$/p' scripts/setup-kamailio-phase-a.sh |
    sed '1d;$d' |
    sed -e "s/\${SERVER_IP}/$server/g" -e 's/\${SIP_PORT}/5080/g' -e 's/\\\$/$/g' \
        -e 's/"db_mode", 2/"db_mode", 0/' -e 's/db_mysql\.so/db_text.so/' \
        -e 's#"mysql://[^"]*"#"text:///w/db"#' |
    grep -v 'modparam("usrloc", "db_url"' > "$work/kamailio.cfg"
# as an older installation: without the rule, which require-login.sh then adds
sed -i.new '/# only our own users may call/,/^    }$/d' "$work/kamailio.cfg"
grep -q 'only our own users' "$work/kamailio.cfg" && exit 1
[ "$before" = "--before" ] || bash scripts/require-login.sh --file $server "$work/kamailio.cfg"

# test accounts, made up here
mkdir "$work/db"
md5_of() { printf '%s' "$1" | { md5sum 2>/dev/null || md5; } | cut -c1-32; }
echo 'table_name(string) table_version(int) ' > "$work/db/version"
echo 'subscriber:7' >> "$work/db/version"
{
    echo 'id(int,auto) username(string) domain(string) password(string) ha1(string) ha1b(string) '
    i=1
    for user in alice bob; do
        echo "$i:$user:$server:unused:$(md5_of "$user:$server:testpw-$user"):unused"
        i=$((i + 1))
    done
} > "$work/db/subscriber"

user_config() {  # name, ip
    cat <<LUA
return { from = "sip:$1@$server", registrar = "sip:$1@$server:5080",
  username = "$1", password = "testpw-$1", local_url = "sip:0.0.0.0:5092;transport=udp",
  media_addr = "$2", stun_enabled = false, mic_device = "tone", speaker_device = "null",
  call_duration_ms = 3000, log_level = { sip = "notice" } }
LUA
}
user_config alice 10.89.78.5 > "$work/alice.lua"
user_config bob 10.89.78.3 > "$work/bob.lua"
# no account, and a "From" at somebody else's domain
cat > "$work/stranger.lua" <<LUA
return { from = "sip:anyone@example.com", registrar = "sip:anyone@$server:5080",
  media_addr = "10.89.78.4", local_url = "sip:0.0.0.0:5092;transport=udp",
  stun_enabled = false, mic_device = "tone", speaker_device = "null",
  call_duration_ms = 3000, log_level = { sip = "notice" } }
LUA

$engine network create --subnet 10.89.78.0/24 $net >/dev/null
$engine run -d --init --name login-server --network $net --ip $server -v "$work":/w relay-server \
    sh -c 'kamailio -c -f /w/kamailio.cfg && exec kamailio -f /w/kamailio.cfg -DD -E' >/dev/null
sleep 4
$engine run -d --init --name login-bob --network $net --ip 10.89.78.3 -v "$work":/w:ro sofia:latest \
    ./build/sip-client -c /w/bob.lua -a serve >/dev/null
sleep 3
call() {  # config, ip
    $engine run --rm --init --network $net --ip "$2" -v "$work":/w:ro sofia:latest \
        timeout 30 ./build/sip-client -c "/w/$1.lua" -a call -t sip:bob@$server:5080 \
        >"$work/$1.log" 2>&1 || true
    sleep 2
}
answered() { $engine logs login-bob 2>&1 | grep -c 'answered incoming call' || true; }

call stranger 10.89.78.4
after_stranger=$(answered)
call alice 10.89.78.5
after_alice=$(answered)
$engine logs login-server >"$work/server.log" 2>&1

failures=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failures=$((failures + 1)); fi; }
check "the configuration is accepted" 'grep -q "config file ok" "$work/server.log"'
$engine logs login-bob >"$work/bob.log" 2>&1
check "bob registered with a password" 'grep -q "registered (200)" "$work/bob.log"'
check "the stranger does not reach bob" '[ "$after_stranger" = 0 ]'
check "a user with a password does" '[ "$after_alice" -gt "$after_stranger" ]'
if [ $failures -ne 0 ]; then
    echo "--- stranger"; tail -n 6 "$work/stranger.log"
    echo "--- alice"; tail -n 6 "$work/alice.log"
    grep -E 'ERROR|CRITICAL' "$work/server.log" | head
    exit 1
fi
echo "require login: all checks passed"
