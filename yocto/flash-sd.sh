#!/bin/bash
# Write the softphone image to an SD card (macOS or Linux).
# Adapted from the iot repository (yocto/flash-sd.sh).
#
# Usage:
#   ./flash-sd.sh                      # auto-detect the SD card
#   ./flash-sd.sh /dev/diskN           # or /dev/sdX (the whole disk)
#   ./flash-sd.sh --list               # list removable disks
#   ./flash-sd.sh --yes /dev/sdX       # no confirmation question
#   ./flash-sd.sh --no-format /dev/sdX # skip the wipe
#   ./flash-sd.sh --no-verify /dev/sdX # skip reading the card back (faster)
#   IMAGE=/path/to.wic.bz2 ./flash-sd.sh
#
# Wi-Fi: give the network the Pi should join; the password is asked for without
# showing it (or taken from the WIFI_PSK environment variable, never from the
# command line, where other users could see it):
#   ./flash-sd.sh --wifi-ssid MyNetwork [--wifi-country IN] /dev/diskN
#   WIFI_PSK='...' ./flash-sd.sh --wifi-ssid MyNetwork /dev/diskN      # environment
#   ./flash-sd.sh --wifi-ssid MyNetwork --wifi-psk-file ~/.wifi-pw ...   # first line of a file
# The password is turned into a derived key and written to the card's boot
# partition as wifi-seed.conf. On first boot it is moved to a file only root can
# read and the copy on the boot partition is removed. It is not in the image.
#
# Account: keep a device's login across a reflash, so that its activation code is not needed
# again. Save the login of the running device first (pull-account.sh), then:
#   ./pull-account.sh <device-address> ~/softphone-kitchen.lua
#   ./flash-sd.sh --account ~/softphone-kitchen.lua /dev/diskN
# The file is checked (account-seed.py: it must be a login the client wrote, nothing else), and
# written to the boot partition as account-seed.lua. On first boot it is checked again, moved to
# the root-only login file and the copy on the boot partition is removed. It is not in the image.
# It holds the device's passwords: keep it outside the repository. It works only while the device
# is still active on the server (do not "devices.py reopen" it).
#
# Internal and system disks are refused unless --force. Uses sudo.

set -Eeuo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MACHINE="${MACHINE:-raspberrypi3-64}"
IMAGES_DIR="$SCRIPT_DIR/build/$MACHINE/images/$MACHINE"

# ── Helpers ───────────────────────────────────────────────────────────
RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'; NC='\033[0m'
log_section() { echo -e "\n${GREEN}═══ $1 ═══${NC}"; }
log_info()    { echo -e "${YELLOW} → $1${NC}"; }
ERROR_SHOWN=0
log_error()   { ERROR_SHOWN=1; echo -e "${RED}ERROR: $1${NC}" >&2; }

# A command that fails under "set -e" ends the script. Say so, with the line, unless an
# error message was already printed: a flash must never stop without a word.
LAST_FAIL_LINE=""
trap 'LAST_FAIL_LINE=$LINENO' ERR
trap 'rc=$?; if [ "$rc" -ne 0 ] && [ "$ERROR_SHOWN" -eq 0 ]; then
        echo -e "${RED}ERROR: flash-sd.sh stopped with exit status $rc (line ${LAST_FAIL_LINE:-?}) and no other message.${NC}" >&2
        echo -e "${RED}       The card may be half written; do not use it. Run again.${NC}" >&2
      fi' EXIT

# shellcheck source=flash-seeds-lib.sh
. "$SCRIPT_DIR/flash-seeds-lib.sh"

# Print the header comment block (everything from line 2 up to the first
# non-comment line), with the leading "# " stripped.
usage() { awk 'NR==1{next} /^#/{sub(/^# ?/,""); print; next} {exit}' "$0"; }

OS="$(uname -s)"

# ── List removable disks (read-only) ─────────────────────────────────
# macOS: a card in the built-in SD reader is reported with Device Location
# "Internal" even though its media is Removable, so filtering on "external"
# alone misses it. Instead walk every physical disk and keep those that are
# External OR have Removable media — the same rule the write-time check uses.
darwin_sd_disks() {
    diskutil list physical 2>/dev/null \
        | awk '/^\/dev\/disk[0-9]+ \(/{print $1}' \
        | while read -r d; do
            info="$(diskutil info "$d" 2>/dev/null)" || continue
            loc="$(echo "$info" | awk -F: '/Device Location/{print $2; exit}' | xargs)"
            rem="$(echo "$info" | awk -F: '/Removable Media/{print $2; exit}' | xargs)"
            if [ "$loc" = "External" ] || [ "$rem" = "Removable" ]; then
                echo "$d"
            fi
        done
}

list_disks() {
    log_section "Candidate removable disks"
    local out=""
    if [ "$OS" = "Darwin" ]; then
        local d info size name
        while read -r d; do
            [ -n "$d" ] || continue
            info="$(diskutil info "$d" 2>/dev/null || true)"
            size="$(echo "$info" | awk -F: '/Disk Size/{print $2; exit}' | xargs)"
            name="$(echo "$info" | awk -F: '/Device \/ Media Name/{print $2; exit}' | xargs)"
            out+="  $d  ${size}  ${name}"$'\n'
        done < <(darwin_sd_disks)
    else
        # RM=1 → removable. Show size/model so the right one is obvious.
        out="$(lsblk -dno NAME,SIZE,RM,TYPE,MODEL 2>/dev/null \
            | awk '$3==1{printf "  /dev/%s  %s  %s\n",$1,$2,$5}')"
    fi
    if [ -n "$out" ]; then
        printf '%s\n' "${out%$'\n'}"
    else
        log_info "No removable disks detected. Insert the SD card and retry."
    fi
}

# Print the device path(s) of removable/external whole disks, one per line.
detect_sd() {
    if [ "$OS" = "Darwin" ]; then
        darwin_sd_disks
    else
        lsblk -dno NAME,RM,TYPE 2>/dev/null \
            | awk '$2==1 && $3=="disk"{print "/dev/"$1}'
    fi
}

# ── Argument parsing ──────────────────────────────────────────────────
ASSUME_YES=0; DO_LIST=0; FORCE=0; SKIP_FORMAT=0
WIFI_SSID=""; WIFI_COUNTRY="IN"; WIFI_SEED_TEXT=""; WIFI_PSK_FILE=""; NO_VERIFY=0
ACCOUNT_FILE=""; ACCOUNT_GIVEN=0; ACCOUNT_SEED_TEXT=""; ACCOUNT_NAME=""
POSARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        -y|--yes)              ASSUME_YES=1 ;;
        -l|--list)             DO_LIST=1 ;;
        --force)               FORCE=1 ;;
        --no-format|--skip-format) SKIP_FORMAT=1 ;;
        --no-verify)           NO_VERIFY=1 ;;
        --wifi-ssid)           WIFI_SSID="${2:-}"; [ $# -ge 2 ] && shift ;;
        --wifi-psk-file)       WIFI_PSK_FILE="${2:-}"; [ $# -ge 2 ] && shift ;;
        --wifi-country)        WIFI_COUNTRY="${2:-}"; [ $# -ge 2 ] && shift ;;
        --account)             ACCOUNT_GIVEN=1; ACCOUNT_FILE="${2:-}"; [ $# -ge 2 ] && shift ;;
        -h|--help)             usage; exit 0 ;;
        -*)                    log_error "unknown option: $1"; usage; exit 1 ;;
        *)                     POSARGS+=("$1") ;;
    esac
    shift
done
set -- ${POSARGS[@]+"${POSARGS[@]}"}

if [ "$DO_LIST" -eq 1 ]; then
    list_disks
    exit 0
fi

# ── Build the Wi-Fi seed (before anything destructive) ────────────────────
if [ -n "$WIFI_SSID" ]; then
    case "$WIFI_COUNTRY" in [A-Z][A-Z]) ;; *) log_error "--wifi-country must be two capital letters, e.g. IN."; exit 1 ;; esac
    command -v python3 >/dev/null || { log_error "python3 is needed to derive the Wi-Fi key."; exit 1; }
    if [ -n "$WIFI_PSK_FILE" ]; then
        [ -f "$WIFI_PSK_FILE" ] || { log_error "--wifi-psk-file: no such file: $WIFI_PSK_FILE"; exit 1; }
        if [ -n "$(find "$WIFI_PSK_FILE" -perm -g+rwx,o+rwx -o -perm +077 2>/dev/null)" ] 2>/dev/null; then
            log_info "Note: $WIFI_PSK_FILE can be read by other users; consider chmod 600."
        fi
        IFS= read -r WIFI_PSK < "$WIFI_PSK_FILE" || [ -n "${WIFI_PSK:-}" ]
    fi
    if [ -z "${WIFI_PSK:-}" ]; then
        printf "  Wi-Fi password for '%s' (not shown): " "$WIFI_SSID" >&2
        read -rs WIFI_PSK < /dev/tty || { echo >&2; log_error "No terminal to ask for the password; use --wifi-psk-file or WIFI_PSK (after sudo: sudo WIFI_PSK=... ./flash-sd.sh)."; exit 1; }
        echo >&2
        printf "  Type it again to be sure: " >&2
        read -rs WIFI_PSK2 < /dev/tty || { echo >&2; log_error "No terminal to ask for the password."; exit 1; }
        echo >&2
        if [ "$WIFI_PSK" != "$WIFI_PSK2" ]; then
            unset WIFI_PSK WIFI_PSK2
            log_error "The two passwords differ. Nothing was written."; exit 1
        fi
        unset WIFI_PSK2
    fi
    if ! WIFI_SEED_TEXT="$(WIFI_SSID="$WIFI_SSID" WIFI_PSK="$WIFI_PSK" WIFI_COUNTRY="$WIFI_COUNTRY" python3 -I "$SCRIPT_DIR/wifi-seed.py")"; then
        log_error "Wi-Fi settings rejected."; exit 1
    fi
    unset WIFI_PSK
fi

# ── Check the account seed (before anything destructive) ──────────────────
if [ "$ACCOUNT_GIVEN" = 1 ]; then
    [ -n "$ACCOUNT_FILE" ] || { log_error "--account needs a file."; exit 1; }
    command -v python3 >/dev/null || { log_error "python3 is needed to check the account file."; exit 1; }
    [ -f "$ACCOUNT_FILE" ] || { log_error "--account: no such file: $ACCOUNT_FILE"; exit 1; }
    if ! ACCOUNT_SEED_TEXT="$(python3 -I "$SCRIPT_DIR/account-seed.py" "$ACCOUNT_FILE")"; then
        log_error "The account file is not a usable login (see above). Nothing was written."; exit 1
    fi
    ACCOUNT_NAME="$(python3 -I "$SCRIPT_DIR/account-seed.py" --name "$ACCOUNT_FILE")"
fi

# ── Resolve the image ─────────────────────────────────────────────────
if [ -n "${IMAGE:-}" ]; then
    IMG="$IMAGE"
elif [ -e "$IMAGES_DIR/softphone-image-$MACHINE.rootfs.wic.bz2" ]; then
    # Stable symlink → newest build.
    IMG="$IMAGES_DIR/softphone-image-$MACHINE.rootfs.wic.bz2"
else
    IMG="$(find "$IMAGES_DIR" -name 'softphone-image-*.wic.bz2' -type f 2>/dev/null | sort | tail -1 || true)"
fi

if [ -z "${IMG:-}" ] || [ ! -e "$IMG" ]; then
    log_error "No image found for MACHINE=$MACHINE."
    log_info  "Looked in: $IMAGES_DIR"
    log_info  "Build one with:  ./build.sh    (or set IMAGE=/path/to.wic.bz2)"
    exit 1
fi
IMG_SIZE="$(du -hL "$IMG" 2>/dev/null | cut -f1)"

# ── Resolve / validate the target device ──────────────────────────────
# Target device: use the one given, otherwise auto-detect the SD card.
DEV="${1:-}"
if [ -z "$DEV" ]; then
    log_section "Detecting SD card"
    CANDIDATES="$(detect_sd)"
    COUNT="$(printf '%s\n' "$CANDIDATES" | grep -c . || true)"
    if [ "$COUNT" -eq 0 ]; then
        log_error "No removable/external disk detected. Insert the SD card and retry,"
        log_error "or pass the device explicitly, e.g.:  $0 /dev/sdX"
        exit 1
    elif [ "$COUNT" -gt 1 ]; then
        log_error "Multiple removable disks detected — refusing to guess which is the SD card."
        log_error "Re-run with the device explicitly, e.g.:  $0 <device>"
        printf '%s\n' "$CANDIDATES" | sed 's/^/    /' >&2
        exit 1
    fi
    DEV="$(printf '%s\n' "$CANDIDATES" | head -1)"
    log_info "Detected SD card: $DEV"
fi

if [ "$OS" = "Darwin" ]; then
    DEV="/dev/$(basename "$DEV")"                  # normalize diskN → /dev/diskN
    case "$DEV" in
        *s[0-9]*) log_error "Give the whole disk (/dev/diskN), not a partition ($DEV)."; exit 1 ;;
    esac
    [ -e "$DEV" ] || { log_error "No such device: $DEV"; exit 1; }

    INFO="$(diskutil info "$DEV" 2>/dev/null || true)"
    [ -n "$INFO" ] || { log_error "diskutil cannot read $DEV"; exit 1; }
    DEV_SIZE="$(echo "$INFO" | awk -F: '/Disk Size/{print $2; exit}' | xargs)"
    DEV_NAME="$(echo "$INFO" | awk -F: '/Device \/ Media Name/{print $2; exit}' | xargs)"
    # "Disk Size: 31.9 GB (31914983424 Bytes) ..." → the parenthesized byte count.
    DEV_BYTES="$(echo "$INFO" | sed -n 's/.*(\([0-9][0-9]*\) Bytes).*/\1/p' | head -1)"
    # macOS reports e.g. "Device Location: Internal/External" and
    # "Removable Media: Fixed/Removable" (there is no "Internal: Yes" field).
    # A safe target is External OR Removable; an internal fixed disk (the
    # system SSD) is refused unless --force.
    LOCATION="$(echo "$INFO" | awk -F: '/Device Location/{print $2; exit}' | xargs)"
    REMOVABLE_MEDIA="$(echo "$INFO" | awk -F: '/Removable Media/{print $2; exit}' | xargs)"
    if [ "$LOCATION" != "External" ] && [ "$REMOVABLE_MEDIA" != "Removable" ]; then
        if [ "$FORCE" -ne 1 ]; then
            log_error "$DEV is not external/removable (Location=${LOCATION:-?}, Media=${REMOVABLE_MEDIA:-?}): $DEV_NAME"
            log_error "Refusing to avoid wiping a system/internal disk. Override with --force only if certain."
            exit 1
        fi
        log_info "$DEV is internal/fixed — proceeding anyway (--force)."
    fi
    TARGET="/dev/r$(basename "$DEV")"              # raw node → much faster writes
    BS="4m"
    UNMOUNT=(diskutil unmountDisk "$DEV")
    EJECT=(diskutil eject "$DEV")
else
    case "$DEV" in /dev/*) ;; *) DEV="/dev/$DEV" ;; esac
    [ -b "$DEV" ] || { log_error "Not a block device: $DEV"; exit 1; }
    TYPE="$(lsblk -dno TYPE "$DEV" 2>/dev/null || true)"
    if [ "$TYPE" != "disk" ]; then
        log_error "$DEV is not a whole disk (type=$TYPE). Give e.g. /dev/sdb, not /dev/sdb1."
        exit 1
    fi
    BASE="$(lsblk -dno NAME "$DEV" 2>/dev/null)"
    REMOVABLE="$(cat "/sys/block/$BASE/removable" 2>/dev/null || echo 0)"
    DEV_SIZE="$(lsblk -dno SIZE "$DEV" 2>/dev/null | xargs)"
    DEV_NAME="$(lsblk -dno MODEL "$DEV" 2>/dev/null | xargs)"
    DEV_BYTES="$(lsblk -bdno SIZE "$DEV" 2>/dev/null | xargs)"   # -b → bytes
    # Refuse the disk that carries the running root filesystem. PKNAME is the
    # parent (whole-disk) kernel name of the partition mounted at /.
    ROOT_SRC="$(findmnt -no SOURCE / 2>/dev/null || true)"
    if [ -n "$ROOT_SRC" ]; then
        ROOT_DISK="$(lsblk -no PKNAME "$ROOT_SRC" 2>/dev/null | head -1 || true)"
        if [ -n "$ROOT_DISK" ] && [ "/dev/$ROOT_DISK" = "$DEV" ]; then
            log_error "$DEV hosts the running root filesystem (/). Refusing."
            exit 1
        fi
    fi
    if [ "$REMOVABLE" != "1" ] && [ "$FORCE" -ne 1 ]; then
        log_error "$DEV is not flagged removable ($DEV_NAME). Refusing. Use --force to override."
        exit 1
    fi
    TARGET="$DEV"
    BS="4M"
    EJECT=(eject "$DEV")
fi

_umount_linux() { for p in "$DEV"?*; do sudo umount "$p" 2>/dev/null || true; done; }

# ── Confirm ───────────────────────────────────────────────────────────
log_section "Flash plan"
REAL_IMG="$(python3 -I -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$IMG")"
IMG_TIME="$(date -r "$(stat -f %m "$REAL_IMG" 2>/dev/null || stat -c %Y "$REAL_IMG")" '+%Y-%m-%d %H:%M' 2>/dev/null || true)"
echo "  Image  : $(basename "$REAL_IMG")"
echo "           built ${IMG_TIME:-?} — check that this is the build you expect"
echo "           ($IMG_SIZE compressed)"
echo "  Machine: $MACHINE"
[ -n "$WIFI_SSID" ] && echo "  Wi-Fi  : $WIFI_SSID ($WIFI_COUNTRY) → boot partition (wifi-seed.conf)"
[ -n "$ACCOUNT_FILE" ] && echo "  Account: device '$ACCOUNT_NAME' → boot partition (account-seed.lua)"
echo "  Target : $DEV  ${DEV_SIZE:+($DEV_SIZE${DEV_NAME:+, $DEV_NAME})}"
echo "  Steps  : unmount → $([ "$SKIP_FORMAT" -eq 1 ] && echo '(skip format)' || echo 'wipe partition table') → write image → sync/eject"
echo ""
echo -e "${RED}  ⚠  ALL DATA ON $DEV WILL BE DESTROYED.${NC}"

if [ "$ASSUME_YES" -ne 1 ]; then
    printf "  Type 'yes' to continue: "
    ANSWER=""
    if ! read -r ANSWER < /dev/tty 2>/dev/null; then
        echo ""
        log_error "No terminal for confirmation. Re-run in an interactive shell, or pass --yes."
        exit 1
    fi
    if [ "$ANSWER" != "yes" ]; then
        log_info "Aborted."
        exit 1
    fi
fi

# ── 1. Unmount ────────────────────────────────────────────────────────
log_section "Unmounting $DEV"
if [ "$OS" = "Darwin" ]; then
    "${UNMOUNT[@]}" || true
else
    _umount_linux
fi

# ── 2. Format (clear the existing partition table) ────────────────────
if [ "$SKIP_FORMAT" -eq 1 ]; then
    log_info "Skipping format (--no-format)."
else
    log_section "Formatting (wiping partition table) on $DEV"
    if [ "$OS" != "Darwin" ] && command -v wipefs >/dev/null 2>&1; then
        sudo wipefs -a "$DEV" || true
    fi
    # Zero the first 16 MiB to clear MBR/GPT + any leftover superblocks.
    # Write the RAW node ($TARGET, /dev/rdiskN on macOS): dd to the buffered
    # whole-disk node (/dev/diskN) is rejected by macOS with "Operation not
    # permitted". On Linux $TARGET == $DEV, so this is correct on both.
    sudo dd if=/dev/zero of="$TARGET" bs="$BS" count=4 conv=fsync 2>/dev/null \
        || sudo dd if=/dev/zero of="$TARGET" bs="$BS" count=4
    sync
    log_info "Partition table cleared."
fi

# ── 3. Write the image ────────────────────────────────────────────────
log_section "Writing image to $DEV (this can take several minutes)"
if command -v pv >/dev/null 2>&1; then
    bzcat "$IMG" | pv | sudo dd of="$TARGET" bs="$BS"
elif [ "$OS" != "Darwin" ]; then
    bzcat "$IMG" | sudo dd of="$TARGET" bs="$BS" status=progress conv=fsync
else
    # BSD dd has no status=progress and pv isn't installed. Auto-print progress
    # by sending SIGINFO to dd every few seconds (exactly what Ctrl-T does) from
    # a background ticker. The write pipeline stays in the FOREGROUND so
    # set -e/pipefail still abort on a failed bzcat (no silent truncation).
    log_info "No 'pv'; auto-printing dd progress every 5s (brew install pv for a bar)."
    (
        # Wait for dd to start (sudo may prompt first), then tick until it exits.
        while ! pgrep -f "dd of=$TARGET" >/dev/null 2>&1; do sleep 1; done
        while pgrep -f "dd of=$TARGET" >/dev/null 2>&1; do
            sudo pkill -INFO -f "dd of=$TARGET" 2>/dev/null || true
            sleep 5
        done
    ) &
    progress_ticker=$!
    bzcat "$IMG" | sudo dd of="$TARGET" bs="$BS"
    kill "$progress_ticker" 2>/dev/null || true
fi

# ── 3.2 Read the card back and compare it with the image ───────────────
# Catches a write that stopped early or went to the wrong image. Done before the
# Wi-Fi seed is added to the boot partition. Skip with --no-verify.
if [ "$NO_VERIFY" -ne 1 ]; then
    log_section "Verifying the card against the image"
    sync
    IMG_BYTES="$(bzcat "$IMG" | wc -c | tr -d ' ')"
    WANT="$(bzcat "$IMG" | shasum -a 256 | cut -d' ' -f1)"
    BLOCKS=$(( (IMG_BYTES + 1048575) / 1048576 ))
    GOT="$(sudo dd if="$TARGET" bs=1048576 count="$BLOCKS" 2>/dev/null | head -c "$IMG_BYTES" | shasum -a 256 | cut -d' ' -f1)"
    if [ "$WANT" != "$GOT" ]; then
        log_error "The card does not match the image (want ${WANT:0:12}…, read ${GOT:0:12}…)."
        log_error "Do not use this card. Try again, or another card or reader."
        exit 1
    fi
    log_info "Verified: ${IMG_BYTES} bytes match the image."
fi

# ── 3.5 Seeds on the FAT boot partition (the first partition) ──────────
# Each seed is read back after it is written. A seed that was asked for and is not on the card
# stops the script with an error: the card boots, but without the Wi-Fi or the login.
SEED_WIFI="not asked"; SEED_ACCOUNT="not asked"; SEEDS_OK=1
if [ -n "$WIFI_SSID" ] || [ -n "$ACCOUNT_FILE" ]; then
    log_section "Writing the seeds to the boot partition"
    write_seeds || SEEDS_OK=0
fi

# ── 4. Flush + eject ──────────────────────────────────────────────────
log_section "Flushing"
sync
"${EJECT[@]}" 2>/dev/null || true

echo ""
echo "  Image      : written$([ "$NO_VERIFY" -eq 1 ] && echo ' (not verified)' || echo ' and verified')"
echo "  Wi-Fi seed : $SEED_WIFI"
echo "  Account    : $SEED_ACCOUNT"
if [ "$SEEDS_OK" -ne 1 ]; then
    log_error "A seed you asked for is NOT on the card. The Pi will boot without it."
    log_error "Run the flash again, or put the seed on the running Pi (see yocto/README.md)."
    exit 1
fi
log_info "Done. $DEV is flashed and safe to remove."
echo ""
echo "  Boot the Pi with a network cable, then:  ssh root@<pi-ip>"
echo "  (development image: empty root password)"
