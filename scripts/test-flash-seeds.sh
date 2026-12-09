#!/bin/bash
# Test the seed step of flash-sd.sh (yocto/flash-seeds-lib.sh) with a stand-in diskutil, so no card
# is needed. Run it in a container:
#   podman run --rm -v "$PWD":/repo:ro sofia:latest bash /repo/scripts/test-flash-seeds.sh
lib=$(dirname "$0")/../yocto/flash-seeds-lib.sh
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
failures=0
check() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; failures=$((failures + 1)); fi; }

mkdir "$work/bin"
# diskutil: "info" fails the first $FAIL_INFO times (the partition is not there yet), then prints
# the mount point; everything else works. FAIL_INFO=-1 means it never appears.
cat >"$work/bin/diskutil" <<'STUB'
#!/bin/sh
case "$1" in
  info)
    n=$(cat "$STATE" 2>/dev/null || echo 0); n=$((n + 1)); echo "$n" >"$STATE"
    if [ "$FAIL_INFO" -lt 0 ] || [ "$n" -le "$FAIL_INFO" ]; then exit 1; fi
    echo "   Mount Point:               $MNT"
    ;;
esac
exit 0
STUB
chmod +x "$work/bin/diskutil"
# a tee that writes something else, to see a bad read-back caught
cat >"$work/bin/badtee" <<'STUB'
#!/bin/sh
cat >/dev/null; for f in "$@"; do printf 'something else\n' >"$f"; done
STUB
chmod +x "$work/bin/badtee"

log_info() { :; }
log_error() { echo "      (error shown) $1" >>"$work/errors"; }
OS=Darwin; DEV=/dev/disk9
export PATH="$work/bin:$PATH" STATE="$work/state" SEED_WAIT=4 SEED_PAUSE=0

. "$lib"
set -euo pipefail    # as in flash-sd.sh: the step must not end the script by itself

WIFI_SEED_TEXT=$'country=IN\nnetwork={\n    ssid=aa\n}'
ACCOUNT_SEED_TEXT=$'return {\n  ["account"] = {\n  },\n}'
ACCOUNT_NAME=front

run() {  # run <fail_info> ; sets rc and the status words
    export FAIL_INFO=$1 MNT="$work/mnt"
    rm -rf "$MNT" "$STATE" "$work/errors"; mkdir "$MNT"
    rc=0; write_seeds || rc=$?
    echo "after write_seeds" >>"$work/reached"
}

WIFI_SSID=net; ACCOUNT_FILE=acct
run 0
check $((rc == 0 ? 0 : 1)) "both seeds written, status 0"
check $([ "$SEED_WIFI" = written ] && [ "$SEED_ACCOUNT" = written ]; echo $?) "both reported as written"
check $(printf '%s\n' "$WIFI_SEED_TEXT" | cmp -s - "$MNT/wifi-seed.conf"; echo $?) "wifi-seed.conf is exactly the text"
check $(printf '%s\n' "$ACCOUNT_SEED_TEXT" | cmp -s - "$MNT/account-seed.lua"; echo $?) "account-seed.lua is exactly the text"

run 3
check $((rc == 0 ? 0 : 1)) "the partition shows up late (3 failures of diskutil info): still written"
check $([ -f "$MNT/wifi-seed.conf" ]; echo $?) "  and the file is there"

run -1
check $((rc == 1 ? 0 : 1)) "the partition never shows up: status 1, and the script goes on (no silent exit)"
check $([ -f "$work/reached" ] && grep -q after "$work/reached"; echo $?) "  the caller was still running afterwards"
check $([ "$SEED_WIFI" = FAILED ] && [ "$SEED_ACCOUNT" = FAILED ]; echo $?) "  both reported as FAILED"
check $(grep -q "Could not mount" "$work/errors"; echo $?) "  and an error message says why"

export FAIL_INFO=0 MNT="$work/mnt"
rm -rf "$MNT" "$STATE" "$work/errors"; mkdir -p "$MNT/wifi-seed.conf"     # a directory in the way: the write fails
rc=0; write_seeds || rc=$?
check $((rc == 1 ? 0 : 1)) "a seed that cannot be written: status 1"
check $([ "$SEED_WIFI" = FAILED ] && [ "$SEED_ACCOUNT" = written ]; echo $?) "  the wifi seed FAILED, the account seed still written"

rm -rf "$MNT" "$STATE" "$work/errors"; mkdir "$MNT"
WRITE_SAVE=$PATH; PATH="$work/bin:$PATH"
boot_mount() { WRITE=(badtee); BOOT_MNT="$MNT"; }       # a card that stores something else
rc=0; write_seeds || rc=$?
check $((rc == 1 ? 0 : 1)) "a seed read back different from what was written: status 1"
check $([ "$SEED_WIFI" = FAILED ]; echo $?) "  reported as FAILED"
unset -f boot_mount; . "$lib"

WIFI_SSID=net; ACCOUNT_FILE=""
run 0
check $([ "$rc" = 0 ] && [ "$SEED_WIFI" = written ] && [ "$SEED_ACCOUNT" = "not asked" ] && [ ! -e "$MNT/account-seed.lua" ]; echo $?) "only wifi asked: account not asked, no account file"

WIFI_SSID=""; ACCOUNT_FILE=""
run -1
check $([ "$rc" = 0 ] && [ "$SEED_WIFI" = "not asked" ]; echo $?) "nothing asked: nothing done, status 0 even with no card"

echo
[ "$failures" = 0 ] && echo "all flash-seeds checks passed" || echo "$failures FAILED"
[ "$failures" = 0 ]
