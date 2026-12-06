#!/bin/sh
# Runs inside the container (see run.sh): a virtual screen, shown in a browser
# through noVNC, with the softphone on it.
export DISPLAY=:99
Xvfb :99 -screen 0 480x360x24 >/dev/null 2>&1 &
sleep 2
# no VNC password: run.sh publishes the web port to this machine only
x11vnc -display :99 -localhost -rfbport 5900 -forever -shared -nopw -quiet >/dev/null 2>&1 &
websockify --web /usr/share/novnc 6080 localhost:5900 >/dev/null 2>&1 &

# The SIP client is local, or (PI_RELAY set, see run-pi.sh) on a Pi, reached through a relay.
if [ -n "$PI_RELAY" ]; then
    set -- /bin/bash /pi-client.sh
else
    set -- /app/build/sip-client -c /app/config/sip-device.lua -a control
fi

umask 077
/app/build/softphone-launcher \
    /opt/java/bin/java --module-path /opt/javafx --add-modules javafx.controls \
    --enable-native-access=javafx.graphics -Dprism.order=sw -cp /opt/softphone \
    softphone.SoftphoneApp \
    -- "$@" &
phone=$!

# no window manager: put the window in the corner and give it the keyboard
n=0
until win=$(xdotool search --name '^Softphone$' 2>/dev/null | head -1) && [ -n "$win" ]; do
    n=$((n + 1))
    [ $n -ge 100 ] && break
    sleep 0.2
done
xdotool windowmove "$win" 0 0 windowfocus "$win" 2>/dev/null

trap 'kill -TERM $phone; wait $phone' INT TERM
wait $phone
