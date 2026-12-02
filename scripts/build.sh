#!/usr/bin/env bash
# Build the STUN container image (Podman preferred, Docker fallback).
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

exec "$engine" build -f Dockerfile -t sofia:latest .
