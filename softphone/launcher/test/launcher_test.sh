#!/bin/sh
# Tests for softphone-launcher, with shell scripts standing in for the Java UI
# and the SIP client.  Usage: launcher_test.sh <path-to-launcher>
L=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export T
failures=0
fail() { echo "FAIL: $*"; failures=$((failures + 1)); }
is() { [ "$1" = "$2" ] || fail "$3: expected [$2], got [$1]"; }
# run <name> <grace-ms> <ui-script> <client-script>; sets status
run() {
    name=$1
    timeout 20 "$L" -g "$2" sh -c "$3" -- sh -c "$4" >"$T/$name.out" 2>"$T/$name.err"
    status=$?
}
alive() { kill -0 "$(cat "$1")" 2>/dev/null; }

# commands flow UI -> client, events client -> UI
run talk 2000 \
    'echo "CALL sip:bob@h"; read e; echo "$e" >"$T/ui.got"; echo QUIT' \
    'read c; echo "$c" >"$T/client.got"; echo REGISTERED; read q; echo "$q" >>"$T/client.got"'
is "$status" 0 "talk: status"
is "$(cat "$T/ui.got")" REGISTERED "talk: event"
is "$(cat "$T/client.got")" "CALL sip:bob@h
QUIT" "talk: commands"
is "$(cat "$T/talk.out")" "" "talk: launcher stdout"

# stderr of both reaches the launcher's stderr
run logs 2000 'echo ui-log >&2' 'echo client-log >&2'
is "$status" 0 "logs: status"
grep -q ui-log "$T/logs.err" || fail "logs: no UI stderr"
grep -q client-log "$T/logs.err" || fail "logs: no client stderr"

# UI dies: the client sees end of file and may finish its work
run uidies 3000 'exit 3' 'while read x; do :; done; echo eof >"$T/uidies.eof"'
is "$status" 1 "uidies: status"
is "$(cat "$T/uidies.eof" 2>/dev/null)" eof "uidies: client saw end of file"

# client dies: the UI sees end of file
run clientdies 3000 'while read x; do :; done; echo eof >"$T/clientdies.eof"' 'exit 4'
is "$status" 1 "clientdies: status"
is "$(cat "$T/clientdies.eof" 2>/dev/null)" eof "clientdies: UI saw end of file"

# killed by a signal counts as failure
run crash 2000 'while read x; do :; done' 'kill -SEGV $$'
is "$status" 1 "crash: status"

# a survivor that ignores end of file is terminated after the grace period
run stuck 300 'exit 0' 'echo $$ >"$T/stuck.pid"; trap "echo term >\"$T/stuck.term\"; exit 0" TERM; while :; do sleep 0.1; done'
is "$status" 1 "stuck: status"
is "$(cat "$T/stuck.term" 2>/dev/null)" term "stuck: got SIGTERM"
alive "$T/stuck.pid" && fail "stuck: client still running"

# ...and killed if it ignores SIGTERM too
run hung 300 'echo $$ >"$T/hung.pid"; trap "" TERM; exec sleep 15' 'exit 0'
is "$status" 1 "hung: status"
alive "$T/hung.pid" && fail "hung: UI still running"

# a program that cannot start
timeout 20 "$L" -g 2000 /nonexistent/ui -- sh -c 'while read x; do :; done; echo eof >"$T/noexec.eof"' 2>"$T/noexec.err"
is "$?" 1 "noexec: status"
is "$(cat "$T/noexec.eof" 2>/dev/null)" eof "noexec: client saw end of file"
grep -q /nonexistent/ui "$T/noexec.err" || fail "noexec: program not named"

# usage errors
for args in "" "ui" "ui --" "-- client" "-g x ui -- client" "-g -1 ui -- client" "-g 5"; do
    # shellcheck disable=SC2086
    timeout 20 "$L" $args >/dev/null 2>&1
    is "$?" 2 "usage [$args]"
done

# stopping the launcher stops both programs
"$L" -g 500 sh -c 'echo $$ >"$T/sig.ui"; exec sleep 15' -- sh -c 'echo $$ >"$T/sig.client"; exec sleep 15' 2>/dev/null &
launcher=$!
n=0
while { [ ! -s "$T/sig.ui" ] || [ ! -s "$T/sig.client" ]; } && [ $n -lt 100 ]; do sleep 0.05; n=$((n + 1)); done
kill -TERM $launcher
wait $launcher
is "$?" 1 "signal: status"
alive "$T/sig.ui" && fail "signal: UI still running"
alive "$T/sig.client" && fail "signal: client still running"

# no spare pipe ends are left open in either program
# (exec, because redirecting the loop would make sh keep a copy of the pipe)
count='exec >"$T/NAME.fds"; for f in /proc/$$/fd/*; do n=${f##*/}; [ "$n" -gt 2 ] && readlink "$f" | grep pipe: ; done; exit 0'
run fds 2000 "$(echo "$count" | sed s/NAME/ui/)" "$(echo "$count" | sed s/NAME/client/)" 3>&- 4>&-
is "$(cat "$T/ui.fds")" "" "fds: UI"
is "$(cat "$T/client.fds")" "" "fds: client"

# works when the launcher is started without stdin and stdout
timeout 20 "$L" -g 2000 sh -c 'echo PING; read r; echo "$r" >"$T/closed.got"' -- sh -c 'read c; echo "got $c"' <&- >&-
is "$?" 0 "closed: status"
is "$(cat "$T/closed.got" 2>/dev/null)" "got PING" "closed: round trip"

[ $failures -eq 0 ] && echo "launcher: all tests passed"
[ $failures -eq 0 ]
