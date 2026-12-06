#!/bin/sh
# Guard rail: the scripts that run ON THE MAC must not install or build anything
# there. All building happens in a container (AGENTS.md); the Mac only runs
# podman, copies the result out and runs it.
#
# Fails if a host-side script runs a package manager, compiler or build tool,
# or a Java from the system. Run by build.sh before anything else; also run it
# by hand after editing these scripts.
cd "$(dirname "$0")" || exit 2
bad=0
tools='brew|port|pip|pip3|npm|npx|yarn|apt|apt-get|cmake|make|gcc|g\+\+|clang|javac|jlink|mvn|gradle|cargo|sudo|java'

for f in build.sh run-mac.py ../../try/run-pi.sh ../../try/pi-relay.py; do
    [ -f "$f" ] || continue
    case "$f" in
    *.sh)
        # a command word: at the start of a line or after ; & | ( or $(
        hits=$(sed 's/#.*$//' "$f" | grep -nE "(^|[;&|(]|[$][(])[[:space:]]*($tools)([[:space:]]|\$)" || true) ;;
    *.py)
        # a tool named as a program to start: "brew", 'javac' ... in a list or call
        hits=$(grep -nE "[\"'\\[,(][[:space:]]*[\"'](${tools})[\"']" "$f" || true) ;;
    esac
    if [ -n "$hits" ]; then
        echo "check-host-clean: $f runs a tool that must not run on the Mac:" >&2
        echo "$hits" | sed 's/^/    /' >&2
        bad=1
    fi
done

# build.sh must not write into system places.
if sed 's/#.*$//' build.sh | grep -nE '(>|cp |mv |mkdir |install )[^#]*(/usr/|/opt/|/Library/|/Applications/|/etc/)' >&2; then
    echo "check-host-clean: build.sh writes outside the build folder" >&2
    bad=1
fi
[ "$bad" = 0 ] && echo "check-host-clean: ok (nothing is installed or built on the Mac)"
exit "$bad"
