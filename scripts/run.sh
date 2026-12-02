#!/usr/bin/env bash
# Run a STUN/TURN/SIP binary inside the container (default: STUN client).
set -euo pipefail
cd "$(dirname "$0")/.."

mode="${1:-client}"
case "$mode" in
  client)
    exec podman run --rm sofia:latest ./build/stun-client "${@:2}"
    ;;
  server)
    exec podman run --rm -p 3478:3478/udp sofia:latest ./build/stun-server "${@:2}"
    ;;
  turn)
    exec podman run --rm -p 3478:3478/udp -p 3478:3478/tcp -p 5349:5349/tcp sofia:latest ./build/turn-server "${@:2}"
    ;;
  sip)
    # Mount the host sip.lua read-only so config edits apply without a rebuild.
    exec podman run --rm -v "$PWD/sip.lua:/app/sip.lua:ro" sofia:latest ./build/sip-client "${@:2}"
    ;;
  *)
    echo "usage: $0 [client|server|turn|sip] [args...]" >&2
    exit 1
    ;;
esac
