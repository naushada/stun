#!/bin/bash
# Build the softphone image in a container (Podman, else Docker).
# Adapted from the iot repository (yocto/build.sh).
#
#   ./build.sh                          # softphone-image for raspberrypi3-64
#   TARGET=alsa-utils ./build.sh        # one recipe
#   SSTATE_MIRROR=1 ./build.sh          # also use the public shared-state mirror
#   ./build.sh shell                    # shell with bitbake ready
#
# Output: yocto/build/<machine>/images/<machine>/*.wic.bz2
# The download and shared-state volumes are the iot repository's, on purpose:
# removing them also costs the iot build its cache.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MACHINE="${MACHINE:-raspberrypi3-64}"
TARGET="${TARGET:-softphone-image}"
IMAGE_NAME="${IMAGE_NAME:-softphone-yocto-builder:latest}"
OUT_DIR="$SCRIPT_DIR/build/$MACHINE"
CONTAINER="softphone-build-$MACHINE"

# Pack this repository's working tree (tracked and new files, not ignored
# ones) for the softphone recipe. Keeps the build independent of what is pushed.
mkdir -p "$SCRIPT_DIR/build"
SRC_TAR="$SCRIPT_DIR/build/stun-src.tar.gz"
( cd "$SCRIPT_DIR/.." && git ls-files -z -co --exclude-standard | grep -zv -e '^tags$' \
    | tar --null -T - -czf "$SRC_TAR" )

CR=$(command -v podman || command -v docker) || { echo "need podman or docker" >&2; exit 1; }

"$CR" build -t "$IMAGE_NAME" -f "$SCRIPT_DIR/Containerfile" "$SCRIPT_DIR"

# :U (Podman) gives the volumes to the build user; Docker does not know it.
own=""; case "$CR" in *podman) own=":U" ;; esac
args=(-e "MACHINE=$MACHINE" -e "SSTATE_MIRROR=${SSTATE_MIRROR:-}"
      -v "$SRC_TAR:/home/builduser/yocto/stun-src.tar.gz:ro"
      -v "$SCRIPT_DIR/meta-softphone:/home/builduser/yocto/meta-softphone:ro"
      -v "iot-yocto-downloads:/home/builduser/yocto/build/downloads$own"
      -v "iot-yocto-sstate:/home/builduser/yocto/build/sstate-cache$own")

if [ "${1:-}" = "shell" ]; then
    exec "$CR" run --rm -it -e YOCTO_SHELL=1 "${args[@]}" "$IMAGE_NAME"
fi

"$CR" rm -f "$CONTAINER" >/dev/null 2>&1 || true
# The container is kept if the build fails, so its logs can be copied out.
# shellcheck disable=SC2086
"$CR" run --name "$CONTAINER" "${args[@]}" "$IMAGE_NAME" $TARGET
mkdir -p "$OUT_DIR"
"$CR" cp "$CONTAINER:/home/builduser/yocto/build/tmp/deploy/." "$OUT_DIR/"
"$CR" rm "$CONTAINER" >/dev/null
echo "Done: $OUT_DIR/"
