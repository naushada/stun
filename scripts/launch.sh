#!/usr/bin/env bash
# Build the image if it does not exist, then run one of the programs in it.
# Podman is preferred; Docker is used when Podman is unavailable.
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"

usage() {
  cat <<USAGE
usage: $0 [--build] <target> [program args...]

targets:
  alice | bob   sip-client with sip-<name>.lua and ~/.sip/<name>.env
  sip           sip-client with sip.lua (settings from your shell, or ~/.sip/sip.env)
  turn          turn-server with turn.lua (from your shell, or ~/.sip/turn.env)
  stun-server   stun-server on udp/3478
  stun-client   stun-client [host[:port]]

--build   rebuild even if the image exists (do this after changing the code)

environment: ENGINE, IMAGE (sofia:latest), SIP_ENV_DIR (~/.sip),
             REC_DIR (<repo>/run-log, mounted at /rec),
             and the config variables in docs/configuration.md

examples:
  $0 alice                          # serve: wait for calls
  MIC_DEVICE=tone $0 bob -a call -t sip:alice@host:5080
  SPEAKER_DEVICE=wav:/rec/alice.wav $0 --build alice
USAGE
}

build=0
if [ "${1:-}" = "--build" ]; then build=1; shift; fi
case "${1:-}" in
  ""|-h|--help) usage; [ -n "${1:-}" ]; exit ;;
  alice|bob|sip|turn|stun-server|stun-client) target="$1"; shift ;;
  *) echo "unknown target '$1'" >&2; usage >&2; exit 1 ;;
esac

engine="${ENGINE:-}"
if [ -z "$engine" ]; then
  if command -v podman >/dev/null 2>&1; then engine=podman
  elif command -v docker >/dev/null 2>&1; then engine=docker
  else echo "podman or docker is required" >&2; exit 1
  fi
fi
image="${IMAGE:-sofia:latest}"
env_dir="${SIP_ENV_DIR:-$HOME/.sip}"

if [ "$build" = 1 ] || ! "$engine" image inspect "$image" >/dev/null 2>&1; then
  echo "building $image with $engine ..." >&2
  "$engine" build -t "$image" "$repo"
fi

opts=(--rm --init)
# Pass a variable through only if this shell has it, so that it overrides the
# env file and an unset one does not.
pass() {
  local name
  for name in "$@"; do
    if [ -n "${!name+set}" ]; then opts+=(-e "$name"); fi
  done
}
env_file() {
  if [ -f "$env_dir/$1.env" ]; then opts+=(--env-file "$env_dir/$1.env"); fi
}

case "$target" in
alice|bob|sip)
  config="sip-$target.lua"
  if [ "$target" = sip ]; then config=sip.lua; fi
  env_file "$target"
  pass SIP_SERVER SIP_USER SIP_DISPLAY_NAME SIP_PASSWORD SIP_LOCAL_PORT SIP_LOG_LEVEL \
       STUN_SERVER RTP_PORT_MIN RTP_PORT_MAX MIC_DEVICE SPEAKER_DEVICE \
       STUN_LOG_BACKEND STUN_LOG_LEVEL
  rec="${REC_DIR:-$repo/run-log}"
  mkdir -p "$rec"
  opts+=(-i --network host --name "sip-$target"
         -v "$repo/$config:/app/sip.lua:ro" -v "$rec:/rec")
  # Real microphone and speaker: pass the sound card in when the host has one.
  if [ -d "${SND_DEVICE:-/dev/snd}" ]; then
    opts+=(--device "${SND_DEVICE:-/dev/snd}")
  fi
  command=(./build/sip-client)
  ;;
turn)
  env_file turn
  pass TURN_PASSWORD TURN_USER TURN_REALM TURN_RELAY_ADDRESS \
       STUN_LOG_BACKEND STUN_LOG_LEVEL
  # Host networking: relay ports are chosen at run time.
  opts+=(--network host --name turn-server -v "$repo/turn.lua:/app/turn.lua:ro")
  command=(./build/turn-server turn.lua)
  ;;
stun-server)
  pass STUN_LOG_BACKEND STUN_LOG_LEVEL
  opts+=(--name stun-server -p 3478:3478/udp)
  command=(./build/stun-server)
  ;;
stun-client)
  pass STUN_LOG_BACKEND STUN_LOG_LEVEL
  command=(./build/stun-client)
  ;;
esac

exec "$engine" run "${opts[@]}" "$image" "${command[@]}" "$@"
