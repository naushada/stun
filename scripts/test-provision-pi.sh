#!/usr/bin/env bash
# Tests provision-pi.sh with a stand-in for ssh. Run in a container:
#   podman run --rm -v "$PWD/scripts:/s:ro" sofia:latest bash /s/test-provision-pi.sh
here="$(cd "$(dirname "$0")" && pwd)"
t="$(mktemp -d)"
failures=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failures=$((failures + 1)); fi; }

# "ssh host command" runs the command with $t/<host> as the home directory
mkdir -p "$t/bin" "$t/local" "$t/new" "$t/old"
cat > "$t/bin/ssh" <<SSH
#!/bin/sh
host=\$1; shift
echo "\$host \$*" >> "$t/ssh.log"
cd "$t/\$host" || exit 255
exec sh -c "\$*"
SSH
chmod +x "$t/bin/ssh"
export PATH="$t/bin:$PATH" SIP_ENV_DIR="$t/local"
unset SIP_SERVER
run() { "$here/provision-pi.sh" "$@" >"$t/out" 2>&1; }

check "stops without peers.env" '! run -s 192.0.2.1:5080 new'
printf 'SOFTPHONE_PEERS_URL=https://x.example/peers.txt\nSOFTPHONE_PEERS_USER=softphone\nSOFTPHONE_PEERS_PASSWORD=s3cr$t "q" `id`\n' > "$t/local/peers.env"
check "stops without a server" '! run new'
check "nothing was sent" '[ ! -e "$t/ssh.log" ]'

check "dry run" 'run -n -s 192.0.2.1:5080 new'
check "dry run masks the password" '! grep -q s3cr "$t/out" && grep -q "PASSWORD=\*" "$t/out"'
check "dry run does not connect" '[ ! -e "$t/ssh.log" ]'

printf 'SIP_SERVER=192.0.2.1:5080\nAUDIO_DEVICE=default\n' > "$t/local/device.env"
check "provisions" 'run new'
f="$t/new/softphone-data/softphone.env"
check "password arrives unchanged" 'grep -qxF "SOFTPHONE_PEERS_PASSWORD=s3cr\$t \"q\" \`id\`" "$f"'
check "settings arrive" 'grep -qx SIP_SERVER=192.0.2.1:5080 "$f" && grep -qx AUDIO_DEVICE=default "$f"'
check "owner only" '[ "$(stat -c %a "$f")" = 600 ] && [ "$(stat -c %a "$t/new/softphone-data")" = 700 ]'
check "password is not printed or on a command line" '! grep -q s3cr "$t/out" "$t/ssh.log"'

mkdir -p "$t/old/softphone-data"
echo 'return { account = { password = "oldsecret" } }' > "$t/old/softphone-data/account.lua"
check "moves saved logins" 'run -f old new'
check "account arrives" 'cmp -s "$t/old/softphone-data/account.lua" "$t/new/softphone-data/account.lua"'
check "missing wifi.lua is reported, not created" 'grep -q "no wifi.lua" "$t/out" && [ ! -e "$t/new/softphone-data/wifi.lua" ]'
check "its content is not shown" '! grep -q oldsecret "$t/out" "$t/ssh.log"'

for bad in '../x' '/etc' "a'; id; '" 'a b'; do
  check "refuses directory $bad" '! run -d "$bad" new'
done
check "refuses an option-like host" '! run -- -oProxyCommand=id'
check "refuses an option-like old host" '! run -f -oProxyCommand=id new'
check "unreachable host fails" '! run nosuchhost'

rm -rf "$t"
[ $failures -eq 0 ] && echo "provision-pi: all checks passed"
[ $failures -eq 0 ]
