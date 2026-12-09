#!/bin/bash
# Test kamailio-restart-policy.sh with DESTDIR (no systemd needed).
#   podman run --rm -v "$PWD":/repo:ro sofia:latest bash /repo/scripts/test-kamailio-restart-policy.sh
script=$(dirname "$0")/kamailio-restart-policy.sh
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
failures=0
check() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; failures=$((failures + 1)); fi; }
f="$work/etc/systemd/system/kamailio.service.d/10-softphone.conf"

DESTDIR="$work" bash "$script" >/dev/null; check $? "installs"
check $([ -f "$f" ]; echo $?) "the drop-in is in the unit's .d directory"
check $(grep -q '^After=.*mysql.service' "$f"; echo $?) "starts after mysql"
check $(grep -q '^After=.*network-online.target' "$f"; echo $?) "starts after the network"
check $(grep -q '^Restart=on-failure' "$f"; echo $?) "restarts on failure"
check $(grep -q '^StartLimitIntervalSec=0' "$f"; echo $?) "never stops retrying"
check $(grep -q 'ExecStart' "$f"; echo $([ $? = 0 ] && echo 1 || echo 0)) "does not replace the package's start command"
sections=$(grep -c '^\[' "$f"); check $((sections == 2 ? 0 : 1)) "only [Unit] and [Service]"
cp "$f" "$work/first"; DESTDIR="$work" bash "$script" >/dev/null
check $(cmp -s "$f" "$work/first"; echo $?) "a second run changes nothing"
bash "$script" --bogus >/dev/null 2>&1; check $([ $? = 1 ]; echo $?) "an unknown option is refused"
DESTDIR="$work" bash "$script" --remove >/dev/null
check $([ ! -e "$f" ] && [ ! -d "$work/etc/systemd/system/kamailio.service.d" ]; echo $?) "--remove takes it and its directory away"
echo; [ "$failures" = 0 ] && echo "all kamailio-restart-policy checks passed" || echo "$failures FAILED"
[ "$failures" = 0 ]
