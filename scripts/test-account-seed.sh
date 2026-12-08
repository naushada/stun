#!/bin/sh
# Test the account seed: account-seed.py (on the computer that flashes the card) and
# softphone-account-seed (first boot on the device), and that they agree.
# Run it in a container (needs sh, python3, bash):
#   podman run --rm -v "$PWD":/repo:ro sofia:latest sh /repo/scripts/test-account-seed.sh
yocto=$(dirname "$0")/../yocto
checker=$yocto/account-seed.py
device=$yocto/meta-softphone/recipes-softphone/softphone/files/softphone-account-seed
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
failures=0
check() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; failures=$((failures + 1)); fi; }

# the file as the client writes it
write() {  # write <path> <body lines...>
    out=$1; shift
    { printf 'return {\n  ["account"] = {\n'; for l in "$@"; do printf '    %s\n' "$l"; done; printf '  },\n}\n'; } >"$out"
}
U='["username"] = "10000000a1b2c3d4",'
P='["password"] = "sipPass123",'
N='["name"] = "Front desk",'
L='["list_password"] = "listPass456",'
C='["confirmed"] = "yes",'

mkdir "$work/s"
write "$work/s/device" "$C" "$L" "$N" "$P" "$U"
write "$work/s/hand" '["password"] = "right pass",' '["username"] = "carol",'
write "$work/s/nopass" "$U"
write "$work/s/nouser" "$P"
write "$work/s/unknown" "$U" "$P" '["extra"] = "x",'
write "$work/s/twice" "$U" "$P" "$P"
write "$work/s/baduser" '["username"] = "a b",' "$P"
write "$work/s/emptyuser" '["username"] = "",' "$P"
write "$work/s/escape" "$U" '["password"] = "pa\ss",'
write "$work/s/quote" "$U" '["password"] = "pa"ss",'
write "$work/s/shortlist" "$U" "$P" '["list_password"] = "short",'
write "$work/s/badconfirm" "$U" "$P" '["confirmed"] = "maybe",'
write "$work/s/spacename" "$U" "$P" '["name"] = " Front",'
write "$work/s/longname" "$U" "$P" '["name"] = "'"$(printf 'n%.0s' $(seq 33))"'",'
write "$work/s/longuser" '["username"] = "'"$(printf 'u%.0s' $(seq 65))"'",' "$P"
printf 'return {\n  ["account"] = {\n    %s\n    %s\n  },\n}\nos.execute("id")\n' "$U" "$P" >"$work/s/trailing"
printf 'return {\n  ["account"] = {\n    %s\n    %s\n  },\n}' "$U" "$P" >"$work/s/nonewline"
printf 'return {\n  ["account"] = {\n    %s\n    %s\n  },\n}\n' "$U" "$P" | sed 's/{$/{ /;2s/$/ /' >"$work/s/spaces"
printf 'os.execute("id")\n' >"$work/s/lua"
printf '' >"$work/s/empty"
printf 'return {\n  ["account"] = {\n    %s\n    ["password"] = "p\001w",\n  },\n}\n' "$U" >"$work/s/control"
printf 'return {\n  ["account"] = {\n    %s\n    ["password"] = "p\303\251w",\n  },\n}\n' "$U" >"$work/s/utf8"
python3 -c "print('x' * 3000)" >"$work/s/big"
write "$work/s/crlf" "$U" "$P"; sed 's/$/\r/' "$work/s/crlf" >"$work/s/crlf2"

good="device hand"
bad="nopass nouser unknown twice baduser emptyuser escape quote shortlist badconfirm spacename longname longuser trailing nonewline spaces lua empty control utf8 big crlf2"

for s in $good; do python3 -I "$checker" "$work/s/$s" >/dev/null 2>&1; check $? "account-seed.py accepts: $s"; done
for s in $bad; do python3 -I "$checker" "$work/s/$s" >/dev/null 2>&1; [ $? != 0 ]; check $? "account-seed.py refuses: $s"; done
python3 -I "$checker" "$work/s/device" | cmp -s - "$work/s/device"
check $? "account-seed.py prints the file unchanged"
[ "$(python3 -I "$checker" --name "$work/s/device")" = "Front desk" ] && [ "$(python3 -I "$checker" --name "$work/s/hand")" = "(no name)" ]
check $? "account-seed.py --name"
python3 -I "$checker" /nonexistent >/dev/null 2>&1; [ $? != 0 ]
check $? "account-seed.py: a missing file is an error"

# the device script: the same files, applied to a fresh state directory
run_device() {  # run_device <seed file or none> -> leaves $work/boot, $work/state
    rm -rf "$work/boot" "$work/state"; mkdir "$work/boot"
    [ "$1" = none ] || cp "$work/s/$1" "$work/boot/account-seed.lua"
    SOFTPHONE_BOOT="$work/boot" SOFTPHONE_STATE="$work/state" sh "$device" >"$work/out" 2>&1
}
for s in $good; do
    run_device $s
    cmp -s "$work/s/$s" "$work/state/account.lua" && [ ! -e "$work/boot/account-seed.lua" ]
    check $? "device applies: $s, and removes the seed"
done
for s in $bad; do
    run_device $s
    [ ! -e "$work/state/account.lua" ] && [ ! -e "$work/boot/account-seed.lua" ] && grep -q ignored "$work/out"
    check $? "device ignores: $s, and removes the seed"
done
run_device device
[ "$(stat -c %a "$work/state/account.lua")" = 600 ] && [ "$(stat -c %a "$work/state")" = 700 ]
check $? "device: the login is for root only"
! grep -q "sipPass123\|listPass456\|10000000a1b2c3d4" "$work/out"
check $? "device: nothing secret is printed"

# an existing login is replaced by a good seed and kept when the seed is bad
run_device none; mkdir -p "$work/state"; cp "$work/s/hand" "$work/state/account.lua"
cp "$work/s/device" "$work/boot/account-seed.lua"
SOFTPHONE_BOOT="$work/boot" SOFTPHONE_STATE="$work/state" sh "$device" >/dev/null 2>&1
cmp -s "$work/s/device" "$work/state/account.lua"
check $? "device: a good seed replaces the old login"
cp "$work/s/nopass" "$work/boot/account-seed.lua"
SOFTPHONE_BOOT="$work/boot" SOFTPHONE_STATE="$work/state" sh "$device" >/dev/null 2>&1
cmp -s "$work/s/device" "$work/state/account.lua"
check $? "device: a bad seed leaves the old login alone"
run_device none; mkdir -p "$work/state"; cp "$work/s/hand" "$work/state/account.lua"
SOFTPHONE_BOOT="$work/boot" SOFTPHONE_STATE="$work/state" sh "$device" >/dev/null 2>&1
cmp -s "$work/s/hand" "$work/state/account.lua"
check $? "device: no seed, nothing changes"

# flash-sd.sh refuses a bad account file before it asks about any disk
if command -v bash >/dev/null; then
    flash=$yocto/flash-sd.sh
    for s in nopass lua; do
        bash "$flash" --account "$work/s/$s" >"$work/out" 2>&1; [ $? != 0 ] && grep -q "not a usable login" "$work/out"
        check $? "flash-sd.sh refuses the account file: $s"
    done
    bash "$flash" --account /nonexistent >"$work/out" 2>&1; [ $? != 0 ] && grep -q "no such file" "$work/out"
    check $? "flash-sd.sh refuses a missing account file"
    bash "$flash" --account >"$work/out" 2>&1; [ $? != 0 ] && grep -q "needs a file" "$work/out"
    check $? "flash-sd.sh: --account needs a file"
fi

echo "failures: $failures"
[ "$failures" = 0 ]
