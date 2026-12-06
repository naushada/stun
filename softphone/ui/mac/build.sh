#!/bin/sh
# Build the softphone screen for this Mac, in a container, and copy the bundle out.
#
#   softphone/ui/mac/build.sh        -> softphone/ui/mac/out/softphone-ui/
#   softphone/ui/mac/out/softphone-ui/softphone-mac PI_ADDRESS SIP_SERVER
#
# The Mac needs Podman and nothing else: no Java, JavaFX, compiler or package.
# Everything is built in the container (Containerfile) and only copied here.
# Intel Macs: the architecture is taken from this machine (uname -m).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
sh "$here/check-host-clean.sh"

case "$(uname -m)" in
arm64) arch=aarch64 ;;
x86_64) arch=x64 ;;
*) echo "unsupported machine: $(uname -m)" >&2; exit 1 ;;
esac
engine=${ENGINE:-podman}
out="$here/out"

# The context is softphone/ui: the sources are there.
"$engine" build -f "$here/Containerfile" --build-arg "MAC_ARCH=$arch" -t softphone-ui-mac "$here/.."

rm -rf "$out"
mkdir -p "$out"
id=$("$engine" create softphone-ui-mac true)
trap '"$engine" rm -f "$id" >/dev/null 2>&1 || true' EXIT
"$engine" cp "$id:/softphone-ui" "$out/"

# Is it for macOS? The first bytes of a 64-bit Mach-O program.
magic=$(od -An -tx1 -N4 "$out/softphone-ui/runtime/bin/java" | tr -d ' \n')
[ "$magic" = "cffaedfe" ] || { echo "runtime/bin/java is not a macOS program (magic $magic)" >&2; exit 1; }
chmod -R u+rwX "$out/softphone-ui"
echo "built: $out/softphone-ui ($(du -sh "$out/softphone-ui" | cut -f1))"
echo "run:   $out/softphone-ui/softphone-mac PI_ADDRESS SIP_SERVER [ENROL_URL]"
