#!/bin/sh
# Build the three images and run the end-to-end check. Screenshots, recordings
# and logs are left in the directory given as $1 (default: a temporary one).
#
#   softphone/e2e/run.sh [output-dir]
set -e
out=${1:-$(mktemp -d)}
mkdir -p "$out"
out=$(cd "$out" && pwd)  # before changing directory: $1 may be relative
cd "$(dirname "$0")/../.."
engine=${ENGINE:-podman}

$engine build -q -t sofia:latest . >/dev/null
$engine build -q -t softphone-ui softphone/ui >/dev/null
$engine build -q -t softphone-e2e softphone/e2e >/dev/null
echo "output: $out"
# no network: everything the test talks to is inside the container
$engine run --rm --init --network none -v "$out":/out softphone-e2e
