#!/usr/bin/env bash
# Test use-domain.sh with real calls: a configuration made for an IP address is
# moved to a host name, which clients then use. The configuration is the one
# from setup-kamailio-phase-a.sh with a text-file database in place of MySQL.
# Needs the sofia:latest image.
set -euo pipefail
cd "$(dirname "$0")/.."
engine=${ENGINE:-podman}
net=domaintest
server=10.89.79.2
name=sip.example.test  # known only to this test network
work=$(mktemp -d)
trap '$engine rm -f domain-server domain-bob >/dev/null 2>&1; $engine network rm -f $net >/dev/null 2>&1; rm -rf "$work"' EXIT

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
# as an older installation, without the login rule
sed -i.new '/# only our own users may call/,/^    }$/d' "$work/kamailio.cfg"
printf 'SIP_DOMAIN=%s\nDBENGINE=MYSQL\n' $server > "$work/kamctlrc"
echo "ENROL_SIP_DOMAIN=$server" > "$work/enrol.env"
echo "PEERS_SIP_SERVER=$server:5080" > "$work/peers.env"
printf "PEERS_DOMAIN=old.example.test\nPEERS_PASSWORD_HASH='\$2a\$14\$abc'\n" > "$work/web.env"
bash scripts/use-domain.sh --files $name "$work/kamailio.cfg" "$work/kamctlrc" \
    "$work/enrol.env" "$work/peers.env" "$work/web.env"

# test accounts of the new domain, made up here
mkdir "$work/db"
md5_of() { printf '%s' "$1" | { md5sum 2>/dev/null || md5; } | cut -c1-32; }
printf 'table_name(string) table_version(int) \nsubscriber:7\n' > "$work/db/version"
{
    echo 'id(int,auto) username(string) domain(string) password(string) ha1(string) ha1b(string) '
    i=1
    for user in alice bob; do
        echo "$i:$user:$name:unused:$(md5_of "$user:$name:testpw-$user"):unused"
        i=$((i + 1))
    done
} > "$work/db/subscriber"

user_config() {  # file, user, domain, ip
    cat > "$work/$1.lua" <<LUA
return { from = "sip:$2@$3", registrar = "sip:$2@$3:5080",
  username = "$2", password = "testpw-$2", local_url = "sip:0.0.0.0:5092;transport=udp",
  media_addr = "$4", stun_enabled = false, mic_device = "tone", speaker_device = "null",
  call_duration_ms = 3000, log_level = { sip = "notice" } }
LUA
}
user_config alice alice $name 10.89.79.5
user_config bob bob $name 10.89.79.3
user_config oldstyle alice $server 10.89.79.6  # still set to the IP address
cat > "$work/stranger.lua" <<LUA
return { from = "sip:anyone@example.com", registrar = "sip:anyone@$name:5080",
  media_addr = "10.89.79.4", local_url = "sip:0.0.0.0:5092;transport=udp",
  stun_enabled = false, mic_device = "tone", speaker_device = "null",
  call_duration_ms = 3000, log_level = { sip = "notice" } }
LUA

$engine network create --subnet 10.89.79.0/24 $net >/dev/null
$engine run -d --init --name domain-server --network $net --ip $server --network-alias $name \
    -v "$work":/w relay-server \
    sh -c 'kamailio -c -f /w/kamailio.cfg && exec kamailio -f /w/kamailio.cfg -DD -E' >/dev/null
sleep 4
$engine run -d --init --name domain-bob --network $net --ip 10.89.79.3 -v "$work":/w:ro sofia:latest \
    ./build/sip-client -c /w/bob.lua -a serve >/dev/null
sleep 3
call() {  # config, ip
    $engine run --rm --init --network $net --ip "$2" -v "$work":/w:ro sofia:latest \
        timeout 30 ./build/sip-client -c "/w/$1.lua" -a call -t sip:bob@$name:5080 \
        >"$work/$1.log" 2>&1 || true
    sleep 2
    $engine logs domain-bob >"$work/bob.log" 2>&1
}
count() { grep -c "$1" "$work/bob.log" || true; }

call stranger 10.89.79.4
after_stranger=$(count 'answered incoming call')
call oldstyle 10.89.79.6
after_old=$(count 'answered incoming call')
call alice 10.89.79.5
after_alice=$(count 'answered incoming call')
ended=$(count 'media stopped')
$engine logs domain-server >"$work/server.log" 2>&1

failures=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failures=$((failures + 1)); fi; }
check "no IP address left in the configuration" '! grep -qF "$server" "$work/kamailio.cfg"'
check "the login rule is there" 'grep -qF "\$fd != \"$name\"" "$work/kamailio.cfg"'
check "the four settings name the host" \
    'grep -qx "SIP_DOMAIN=$name" "$work/kamctlrc" && grep -qx "ENROL_SIP_DOMAIN=$name" "$work/enrol.env" &&
     grep -qx "PEERS_SIP_SERVER=$name:5080" "$work/peers.env" && grep -qx "PEERS_DOMAIN=$name" "$work/web.env"'
check "other settings are untouched" \
    'grep -qx "DBENGINE=MYSQL" "$work/kamctlrc" && grep -qF "\$2a\$14\$abc" "$work/web.env"'
check "the configuration is accepted" 'grep -q "config file ok" "$work/server.log"'
check "bob registered by name" 'grep -q "registered (200)" "$work/bob.log"'
check "a stranger does not reach bob" '[ "$after_stranger" = 0 ]'
check "a client still set to the IP does not either" '[ "$after_old" = 0 ]'
check "a user set to the name does" '[ "$after_alice" = 1 ]'
check "bob gets the hang-up" '[ "$ended" -ge 1 ]'
if [ $failures -ne 0 ]; then
    echo "--- alice"; tail -n 8 "$work/alice.log"
    echo "--- bob"; tail -n 8 "$work/bob.log"
    grep -E 'ERROR|CRITICAL' "$work/server.log" | head
    exit 1
fi
echo "use domain: all checks passed"
