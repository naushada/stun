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
  # -e NAME passes the variable through from this shell, if it is set.
  exec "$engine" run --rm --network host \
    -e TURN_PASSWORD -e TURN_USER -e TURN_REALM -e TURN_RELAY_ADDRESS \
    -v "$PWD/turn.lua:/app/turn.lua:ro" \
    sofia:latest ./build/turn-server "${@:2}"
  ;;
sip)
  mkdir -p run-log
  # Mount the host sip.lua read-only so config edits apply without a rebuild.
  # Secrets and test devices come from this shell's environment.
  exec "$engine" run --rm --network=host \
    -e SIP_SERVER -e SIP_USER -e SIP_PASSWORD -e SIP_LOCAL_PORT -e SIP_LOG_LEVEL \
    -e STUN_SERVER -e RTP_PORT_MIN -e RTP_PORT_MAX -e MIC_DEVICE -e SPEAKER_DEVICE \
    -v "$PWD/sip.lua:/app/sip.lua:ro" -v "$PWD/run-log:/rec" sofia:latest ./build/sip-client "${@:2}"
  ;;
*)
  echo "usage: $0 [client|server|turn|sip] [args...]" >&2
  exit 1
  ;;
esac
