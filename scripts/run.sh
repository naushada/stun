#!/usr/bin/env bash
# Run the STUN client (default) or server inside the container.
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
    exec podman run --rm sofia:latest ./build/sip-client "${@:2}"
    ;;
  *)
    echo "usage: $0 [client|server|turn|sip] [args...]" >&2
    exit 1
    ;;
esac
