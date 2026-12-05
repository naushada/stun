#!/bin/sh
# Runs inside the test container (see run.sh). Alice uses the softphone
# (launcher + UI + SIP client), Bob is sip-client in serve mode, and both
# register with a local Kamailio. The window is driven with simulated pointer
# events on a virtual display.
fx="--module-path /opt/javafx --add-modules javafx.controls"
java=/opt/java/bin/java
cd /tmp
failures=0

check() {  # description, shell condition
    if eval "$2"; then
        echo "ok   $1"
    else
        echo "FAIL $1"
        failures=$((failures + 1))
    fi
}

# Wait up to $2 seconds for at least $4 (default 1) lines matching $1 in file $3.
await() {
    n=0
    while true; do
        found=$(grep -c -- "$1" "$3" 2>/dev/null)
        [ "${found:-0}" -ge "${4:-1}" ] && return 0
        [ $n -ge $(($2 * 10)) ] && return 1
        sleep 0.1
        n=$((n + 1))
    done
}

config() {  # user, port
    cat <<LUA
return { from = "sip:$1@127.0.0.1", registrar = "sip:$1@127.0.0.1:5060",
  local_url = "sip:$1@127.0.0.1:$2", media_addr = "127.0.0.1", stun_enabled = false,
  mic_device = "tone", speaker_device = "wav:/out/$1.wav", log_level = { sip = "debug" } }
LUA
}
# Alice has no account yet: it is entered on the setup screens.
cat > alice.lua <<LUA
return { from = "sip:127.0.0.1", registrar = "sip:127.0.0.1:5060",
  account_file = "/tmp/account.lua",
  local_url = "sip:0.0.0.0:5090", media_addr = "127.0.0.1", stun_enabled = false,
  mic_device = "tone", speaker_device = "wav:/out/alice.wav", log_level = { sip = "debug" } }
LUA
config bob 5092 > bob.lua

# the registrar, with the packaged default configuration (no authentication)
kamailio -DD -E >/out/kamailio.log 2>&1 &
sleep 2

/app/build/sip-client -c bob.lua -a serve 2>/out/bob.log &
bob=$!
check "bob registered" 'await "registered (200)" 10 /out/bob.log'

mkdir www ui
printf 'sip:carol@127.0.0.1:5060 Carol\nsip:bob@127.0.0.1:5060 Bob\n' > www/peers.txt
/opt/java/bin/jwebserver -d /tmp/www -p 8000 >/out/web.log 2>&1 &
/opt/java/bin/javac $fx -d ui /ui/src/softphone/*.java
cp /ui/src/softphone/softphone.css ui/softphone/

Xvfb :99 -screen 0 480x360x24 >/dev/null 2>&1 &
export DISPLAY=:99
export SOFTPHONE_SETUP=1
# There is no Wi-Fi here: a stand-in for wifi-helper with a saved network.
cat > fake-wifi.sh <<'FAKE'
while read -r line; do
    echo "$line" >> /out/wifi.log
    case "$line" in
        SCAN) echo SCAN_END ;;
        USE_SAVED) echo CONNECTED ;;
        QUIT) exit 0 ;;
    esac
done
FAKE
rm -f /out/wifi.log
export SOFTPHONE_WIFI="sh /tmp/fake-wifi.sh"
sleep 3

/app/build/softphone-launcher \
    $java $fx --enable-native-access=javafx.graphics -Dprism.order=sw -cp /tmp/ui \
    softphone.SoftphoneApp http://127.0.0.1:8000/peers.txt \
    -- /app/build/sip-client -c alice.lua -a control 2>/out/alice.log &
launcher=$!

shot() { import -window root "/out/$1.png"; }
check "peer list fetched" 'await "GET /peers.txt" 20 /out/web.log'
sleep 3

# Put the window at the origin, then use it as a person would.
win=$(xdotool search --name '^Softphone$' | head -1)
xdotool windowmove "$win" 0 0
xdotool windowfocus "$win"
sleep 1

# Setup: type each answer, roll the wheel up four notches to Enter and press.
answer() {
    xdotool type --delay 100 "$1"
    xdotool mousemove 240 160 click --repeat 4 --delay 200 4
    sleep 0.5
    xdotool click 2
    sleep 1
}
shot 0-wifi
xdotool mousemove 240 160 click 2  # the wheel starts on "Saved network"
check "saved Wi-Fi chosen" 'await "^USE_SAVED" 10 /out/wifi.log'
check "Wi-Fi helper told to quit" 'await "^QUIT" 10 /out/wifi.log'
sleep 1
shot 0-setup
answer alice
answer wheelpass123
check "alice registered after setup" 'await "SIP IN text=SIP/2.0 200" 20 /out/alice.log'
check "login saved, owner only" '[ "$(stat -c %a /tmp/account.lua)" = 600 ] && grep -q alice /tmp/account.lua'
check "password not in the log" '! grep -q wheelpass123 /out/alice.log'
sleep 2

# Roll the wheel one notch down to Bob and press it.
shot 1-ready
xdotool mousemove 240 160 click 5
sleep 1
shot 2-bob
xdotool click 2
check "INVITE to bob" 'await "SIP OUT INVITE target=sip:bob@" 10 /out/alice.log'
check "call connected" 'await "media negotiated" 10 /out/alice.log'
sleep 5
shot 3-connected

xdotool mousemove 355 325 click 1  # Disconnect
check "alice stopped audio on Disconnect" 'await "media stopped" 10 /out/alice.log'
check "bob saw the hang-up" 'await "media stopped" 10 /out/bob.log'
sleep 2
shot 4-ended

# A second call with the Call button, ended by pressing the wheel.
xdotool mousemove 120 325 click 1
check "second call connected" 'await "media negotiated" 10 /out/alice.log 2'
sleep 3
xdotool mousemove 240 160 click 2
check "a wheel press hangs up" 'await "media stopped" 10 /out/alice.log 2'
check "bob saw it" 'await "media stopped" 10 /out/bob.log 2'
sleep 2  # presses just after a call ends are ignored

# A third call, ended by stopping the launcher.
xdotool mousemove 120 325 click 1
check "third call connected" 'await "media negotiated" 10 /out/alice.log 3'
sleep 3
kill -TERM $launcher
wait $launcher
echo "     launcher exit status $? (1 is expected when it is stopped)"
check "third call ended for bob" 'await "media stopped" 10 /out/bob.log 3'
check "third call ended for alice" 'await "media stopped" 1 /out/alice.log 3'
check "alice unregistered" 'grep -qE "Expires: ?0|expires=0" /out/alice.log'
check "no SIP stack errors" '! grep -q "stack error" /out/alice.log /out/bob.log'
check "nothing left running" '! pgrep -f "SoftphoneApp|a control" >/dev/null'

echo "--- audio"
grep -ho "media stopped.*jb_overflows=[0-9]*" /out/alice.log /out/bob.log
echo "--- launcher messages and Java exceptions"
grep -h "softphone-launcher\|Exception" /out/alice.log | head
kill $bob

[ $failures -eq 0 ] && echo "chain: all checks passed"
[ $failures -eq 0 ]
