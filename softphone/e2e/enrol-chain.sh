#!/bin/sh
# Runs inside the test container (see enrol.sh): a new device enrols with the
# real service, registers with a local Kamailio and confirms. kamctl is a
# stand-in, and this Kamailio asks for no password.
cd /tmp
fx="--module-path /opt/javafx --add-modules javafx.controls"
export PYTHONDONTWRITEBYTECODE=1
failures=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failures=$((failures + 1)); fi; }

serial=10000000a1b2c3d4
printf '#!/bin/sh\necho "$1 $2" >> /out/kamctl.log\n' > /usr/local/bin/kamctl
chmod 755 /usr/local/bin/kamctl
cat > device.lua <<LUA
return { from = "sip:127.0.0.1", registrar = "sip:127.0.0.1:5060",
  account_file = "/tmp/account.lua", local_url = "sip:0.0.0.0:5090",
  media_addr = "127.0.0.1", stun_enabled = false, mic_device = "tone",
  speaker_device = "null", log_level = { sip = "debug" } }
LUA

kamailio -DD -E >/out/kamailio.log 2>&1 &
code=$(python3 /enrol/devices.py --file /tmp/devices.lua add $serial "Front desk" |
    sed -n 's/^activation code: //p')
python3 /e2e/enrol_tcp.py 2>/out/service.log &
service=$!
sleep 2
/opt/java/bin/javac $fx -d driver /ui/src/softphone/*.java /e2e/EnrolDriver.java || exit 1

device() {  # code or -, log name
    timeout 90 /opt/java/bin/java $fx \
        -cp driver softphone.EnrolDriver http://127.0.0.1:8099 $serial "$1" \
        /app/build/sip-client -c device.lua -a control >"/out/$2.out" 2>"/out/$2.log"
}

check "a new device enrols and registers" 'device "$code" first'
check "it takes the name the admin gave" 'grep -q "enrolled as Front desk" /out/first.out'
check "the account was created" 'grep -q "^add $serial@127.0.0.1" /out/kamctl.log'
check "the server knows it is done" 'python3 /enrol/devices.py --file /tmp/devices.lua list | grep -q " active "'
check "saved, confirmed, owner only" \
    '[ "$(stat -c %a account.lua)" = 600 ] && grep -q "\[\"confirmed\"\] = \"yes\"" account.lua'
check "no code or password in the logs" \
    'pw=$(sed -n "s/.*\[\"password\"\] = \"\([a-z0-9]*\)\".*/\1/p" account.lua); [ -n "$pw" ] &&
     ! grep -qE "$code|$pw" /out/first.out /out/first.log /out/service.log'
check "next start: enrolled without a code or the server" 'device - second'
check "  and the server was not asked" '! grep -q "status WORKING" /out/second.out'

# The app itself: a second new device, its code entered on the wheel keyboard.
await() {  # pattern, seconds, file
    n=0
    until grep -q -- "$1" "$3" 2>/dev/null; do
        [ $n -ge $(($2 * 10)) ] && return 1
        sleep 0.1
        n=$((n + 1))
    done
}
second=10000000ffff0000
code2=$(python3 /enrol/devices.py --file /tmp/devices.lua add $second "Hall" |
    sed -n 's/^activation code: //p')
sed -e 's/account.lua/app-account.lua/' -e 's/5090/5094/' device.lua > app.lua
cp /ui/src/softphone/softphone.css driver/softphone/
Xvfb :99 -screen 0 480x360x24 >/dev/null 2>&1 &
export DISPLAY=:99 SOFTPHONE_ENROL=http://127.0.0.1:8099 SOFTPHONE_SERIAL=$second
sleep 3
/app/build/softphone-launcher \
    /opt/java/bin/java $fx --enable-native-access=javafx.graphics -Dprism.order=sw -cp /tmp/driver \
    softphone.SoftphoneApp -- /app/build/sip-client -c app.lua -a control 2>/out/app.log &
launcher=$!
sleep 8
win=$(xdotool search --name '^Softphone$' | head -1)
xdotool windowmove "$win" 0 0
xdotool windowfocus "$win"
sleep 1
import -window root /out/1-code.png
xdotool type --delay 150 "$code2"
xdotool mousemove 240 180 click 4  # one notch up from "a" is Enter
sleep 0.5
xdotool click 2
check "app: the code typed on screen activates the device" \
    'await "peers served to $second" 30 /out/service.log'
sleep 3
import -window root /out/2-ready.png
check "app: saved and confirmed" 'grep -qF "[\"confirmed\"] = \"yes\"" app-account.lua'
check "app: no code in the logs" '! grep -q "$code2" /out/app.log /out/service.log'
kill -TERM $launcher
wait $launcher
kill $service

[ $failures -eq 0 ] && echo "enrolment chain: all checks passed"
[ $failures -eq 0 ]
