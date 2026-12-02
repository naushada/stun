#!/usr/bin/env bash
# Run a STUN/TURN/SIP binary inside the container (default: STUN client).
# Podman is preferred; Docker is used when Podman is unavailable.
set -euo pipefail
cd "$(dirname "$0")/.."

if command -v podman >/dev/null 2>&1; then
  engine=podman
elif command -v docker >/dev/null 2>&1; then
  engine=docker
else
  echo "podman or docker is required" >&2
  exit 1
fi

mode="${1:-client}"
case "$mode" in
  client)
    exec "$engine" run --rm sofia:latest ./build/stun-client "${@:2}"
    ;;
  server)
    exec "$engine" run --rm -p 3478:3478/udp sofia:latest ./build/stun-server "${@:2}"
    ;;
  turn)
    # Host networking: each allocation binds an ephemeral relay port, which a
    # static -p mapping cannot publish. The config is mounted read-only.
    exec "$engine" run --rm --network host \
      -v "$PWD/turn.lua:/app/turn.lua:ro" \
      sofia:latest ./build/turn-server "${@:2}"
    ;;
  sip)
    # Mount the host sip.lua read-only so config edits apply without a rebuild.
    exec "$engine" run --rm -v "$PWD/sip.lua:/app/sip.lua:ro" sofia:latest ./build/sip-client "${@:2}"
    ;;
  *)
    echo "usage: $0 [client|server|turn|sip] [args...]" >&2
    exit 1
    ;;
esac
