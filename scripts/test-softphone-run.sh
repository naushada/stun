#!/bin/sh
# Test softphone-run (the boot script of the device image) with stand-in programs.
# Run it in a container: it only needs a POSIX shell, od, head and tr.
#   podman run --rm -v "$PWD":/repo:ro sofia:latest sh /repo/scripts/test-softphone-run.sh
script=$(dirname "$0")/../yocto/meta-softphone/recipes-softphone/softphone/files/softphone-run
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin" "$work/state" "$work/share" "$work/stubs"
failures=0
check() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; failures=$((failures + 1)); fi; }

# stand-ins: each writes what it was given, one word per line, to $work/<name>.args
for prog in web-bridge sip-client wifi-helper; do
    cat >"$work/bin/$prog" <<STUB
#!/bin/sh
for a in "\$@"; do echo "\$a"; done >"$work/$prog.args"
echo "\${WEB_BRIDGE_TOKEN:-}" >"$work/$prog.token"
STUB
    chmod +x "$work/bin/$prog"
done
cat >"$work/stubs/nslookup" <<STUB
#!/bin/sh
echo "\$1" >>"$work/nslookup.log"
STUB
chmod +x "$work/stubs/nslookup"

run() {  # run <env assignments...> -- <arguments>
    rm -f "$work"/*.args "$work"/*.token "$work/nslookup.log"
    env -i PATH="$work/stubs:$PATH" SOFTPHONE_BIN="$work/bin" SOFTPHONE_SHARE="$work/share" \
        SOFTPHONE_STATE="$work/state" SOFTPHONE_RUN="$work/run" SIP_SERVER=sip.example.test:5080 "$@" 2>/dev/null
}

# serve (the default): the name is waited for, then the client answers calls
run sh "$script"
[ "$(cat "$work/sip-client.args" | tr '\n' ' ')" = "-c $work/share/config/sip-serve.lua -a serve " ]
check $? "serve: the client is started in serve mode"
[ "$(cat "$work/nslookup.log")" = sip.example.test ]
check $? "serve: the name is looked up without the port"
[ ! -e "$work/web-bridge.args" ]
check $? "serve: no web page"

# control
run SOFTPHONE_ACTION=control sh "$script"
[ "$(cat "$work/sip-client.args" | tr '\n' ' ')" = "-c $work/share/config/sip-device.lua -a control " ] && [ -p "$work/run/commands" ]
check $? "control: the client takes commands from a FIFO"

# web, local: the page is served at once; the bridge starts this script as the client
run SOFTPHONE_ACTION=web SOFTPHONE_ENROL=https://enrol.example.test sh "$script"
expected="-b
127.0.0.1
-p
8080
-d
$work/share/web
-w
$work/bin/wifi-helper
-E
https://enrol.example.test
--
$script
client"
[ "$(cat "$work/web-bridge.args")" = "$expected" ]
check $? "web: web-bridge gets the address, the page, the helper, the enrolment server and the client step"
[ ! -e "$work/nslookup.log" ]
check $? "web: the page does not wait for the network"
[ "$(cat "$work/web-bridge.token")" = "" ] && [ ! -e "$work/state/web-token" ]
check $? "web: no token on a local address"

# web without an enrolment server, on another port
run SOFTPHONE_ACTION=web SOFTPHONE_WEB_PORT=9000 sh "$script"
grep -q '^9000$' "$work/web-bridge.args" && ! grep -q '^-E$' "$work/web-bridge.args"
check $? "web: another port, and no -E without an enrolment server"

# web on all addresses: a token, made once, owner only, given in the environment and not on the command line
run SOFTPHONE_ACTION=web SOFTPHONE_WEB_ADDRESS=0.0.0.0 sh "$script"
token=$(cat "$work/state/web-token")
[ "${#token}" = 48 ] && [ "$(cat "$work/web-bridge.token")" = "$token" ] && ! grep -q "$token" "$work/web-bridge.args"
check $? "web: another address gets a 48-digit token, in the environment only"
[ "$(stat -c %a "$work/state/web-token")" = 600 ]
check $? "web: the token file is owner only"
run SOFTPHONE_ACTION=web SOFTPHONE_WEB_ADDRESS=0.0.0.0 sh "$script"
[ "$(cat "$work/web-bridge.token")" = "$token" ]
check $? "web: the token is kept between starts"

# the client step, started by the bridge: wait for the name, then the client in control mode on the bridge's pipes
run SOFTPHONE_ACTION=web sh "$script" client
[ "$(cat "$work/nslookup.log")" = sip.example.test ] &&
    [ "$(cat "$work/sip-client.args" | tr '\n' ' ')" = "-c $work/share/config/sip-device.lua -a control " ]
check $? "client step: the name is waited for, then the client is started"

# an incoming call: answered at once when no display is connected, else it rings
cat >"$work/bin/sip-client" <<STUB
#!/bin/sh
echo "\${SOFTPHONE_AUTOANSWER:-unset}" >"$work/autoanswer"
STUB
mkdir -p "$work/drm/card0-HDMI-A-1" "$work/drm/card0-DSI-1"
echo disconnected >"$work/drm/card0-HDMI-A-1/status"
run SOFTPHONE_ACTION=web SOFTPHONE_DRM="$work/drm" sh "$script" client
[ "$(cat "$work/autoanswer")" = 1 ]
check $? "autoanswer: on by default when no display is connected"
echo connected >"$work/drm/card0-HDMI-A-1/status"
run SOFTPHONE_ACTION=web SOFTPHONE_DRM="$work/drm" sh "$script" client
[ "$(cat "$work/autoanswer")" = 0 ]
check $? "autoanswer: off by default when a display is connected"
run SOFTPHONE_ACTION=web SOFTPHONE_DRM="$work/drm" SOFTPHONE_AUTOANSWER=1 sh "$script" client
[ "$(cat "$work/autoanswer")" = 1 ]
check $? "autoanswer: SOFTPHONE_AUTOANSWER=1 wins over a display"
run SOFTPHONE_ACTION=web SOFTPHONE_DRM="$work/nothing" sh "$script" client
[ "$(cat "$work/autoanswer")" = 1 ]
check $? "autoanswer: no drm directory means no display"
run SOFTPHONE_ACTION=control SOFTPHONE_DRM="$work/drm" sh "$script"
[ "$(cat "$work/autoanswer")" = 0 ]
check $? "autoanswer: control mode decides the same way"

# the boot Wi-Fi step stays out of the way in web mode
connect=$(dirname "$script")/softphone-wifi-connect
mkdir -p "$work/state2"
SOFTPHONE_ACTION=web sh "$connect"
check $? "wifi-connect: does nothing in web mode"

# the OLED service: off unless SOFTPHONE_OLED=1, and then oled-ui is given its settings
oled=$(dirname "$script")/softphone-oled-run
cat >"$work/bin/oled-ui" <<STUB
#!/bin/sh
for a in "\$@"; do echo "\$a"; done >"$work/oled-ui.args"
echo "\${WEB_BRIDGE_TOKEN:-}" >"$work/oled-ui.token"
STUB
chmod +x "$work/bin/oled-ui"
orun() {  # orun <env assignments...>
    rm -f "$work/oled-ui.args" "$work/oled-ui.token"
    env -i PATH="$PATH" SOFTPHONE_BIN="$work/bin" SOFTPHONE_STATE="$work/state" "$@" sh "$oled" 2>/dev/null
}
orun
[ $? = 0 ] && [ ! -e "$work/oled-ui.args" ]
check $? "oled: not started unless SOFTPHONE_OLED=1, and that is not a failure"
orun SOFTPHONE_OLED=1 SOFTPHONE_ACTION=serve
[ $? = 0 ] && [ ! -e "$work/oled-ui.args" ]
check $? "oled: not started in serve mode (it needs the page's server)"
orun SOFTPHONE_OLED=1
[ "$(tr '\n' ' ' <"$work/oled-ui.args")" = "-p 8080 -i /dev/i2c-1 -a 0x3c -c /dev/gpiochip0 -g 17,22,4,5,6 " ]
check $? "oled: the defaults"
orun SOFTPHONE_OLED=1 SOFTPHONE_WEB_PORT=9000 OLED_I2C_ADDRESS=0x3d OLED_FLIP=1 OLED_GPIO_LINES=1,2,3,4,5
[ "$(tr '\n' ' ' <"$work/oled-ui.args")" = "-p 9000 -i /dev/i2c-1 -a 0x3d -c /dev/gpiochip0 -g 1,2,3,4,5 -F " ]
check $? "oled: the settings are passed on"
[ "$(cat "$work/oled-ui.token")" = "$token" ] && ! grep -q "$token" "$work/oled-ui.args"
check $? "oled: the page's token goes in the environment, not on the command line"
run SOFTPHONE_ACTION=web SOFTPHONE_OLED=1 SOFTPHONE_DRM="$work/nothing" sh "$script" client
[ "$(cat "$work/autoanswer")" = 0 ]
check $? "autoanswer: off with the OLED, though no display is connected"

echo "failures: $failures"
[ "$failures" = 0 ]
