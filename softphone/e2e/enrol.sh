#!/bin/sh
# Build the images and run the enrolment check. Logs are left in the directory
# given as $1 (default: a temporary one).
#
#   softphone/e2e/enrol.sh [output-dir]
set -e
out=${1:-$(mktemp -d)}
mkdir -p "$out"
out=$(cd "$out" && pwd)
cd "$(dirname "$0")/../.."
engine=${ENGINE:-podman}

$engine build -q -t sofia:latest . >/dev/null
$engine build -q -t softphone-ui softphone/ui >/dev/null
$engine build -q -t softphone-e2e softphone/e2e >/dev/null
echo "output: $out"
$engine run --rm --init --network none -v "$out":/out -v "$PWD/server/enrol":/enrol:ro \
    -v "$PWD/softphone/e2e":/e2e:ro softphone-e2e sh /e2e/enrol-chain.sh
