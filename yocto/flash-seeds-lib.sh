#!/bin/bash
# Functions of flash-sd.sh that put the seeds (wifi-seed.conf, account-seed.lua) on the card's
# boot partition and check that they are there. Sourced by flash-sd.sh and by
# scripts/test-flash-seeds.sh; not run on its own.
#
# Needs from the caller: OS (Darwin or Linux), DEV (the whole disk, /dev/diskN or /dev/sdX),
# log_info and log_error.
#
# Why a file of its own: this step used to stop the whole script with no message when macOS had
# not yet seen the card's partitions after the write (set -e on a failing "diskutil info"). The
# steps here never end the script by accident: they return a status the caller reports.

SEED_WAIT="${SEED_WAIT:-20}"     # seconds to wait for the boot partition to appear
SEED_PAUSE="${SEED_PAUSE:-1}"    # the pause between tries (the tests set 0)

BOOT_MNT=""        # where the boot partition is mounted, set by boot_mount
BOOT_PART=""       # Linux: its device node
BOOT_TMP=0         # Linux: 1 when boot_mount made the directory
WRITE=()           # how to write a file there (tee, or sudo tee)

# Mount the card's first (FAT) partition, waiting for it to appear. Sets BOOT_MNT.
# Returns 1 if it never did.
boot_mount() {
    local i
    BOOT_MNT=""
    for ((i = 0; i < SEED_WAIT; i++)); do
        if [ "$OS" = "Darwin" ]; then
            WRITE=(tee)
            diskutil mountDisk "$DEV" >/dev/null 2>&1 || true
            diskutil mount "${DEV}s1" >/dev/null 2>&1 || true
            BOOT_MNT="$(diskutil info "${DEV}s1" 2>/dev/null \
                | awk -F: '/Mount Point/{sub(/^[ \t]+/,"",$2); print $2; exit}' || true)"
        else
            WRITE=(sudo tee)
            sudo partprobe "$DEV" 2>/dev/null || true
            BOOT_PART="$(lsblk -rno NAME,LABEL "$DEV" 2>/dev/null | awk '$2=="boot"{print "/dev/"$1; exit}' || true)"
            [ -n "$BOOT_PART" ] || BOOT_PART="$(lsblk -rno NAME "$DEV" 2>/dev/null | sed -n '2p' | sed 's|^|/dev/|' || true)"
            if [ -n "$BOOT_PART" ]; then
                BOOT_MNT="$(mktemp -d)"
                if sudo mount "$BOOT_PART" "$BOOT_MNT" 2>/dev/null; then
                    BOOT_TMP=1
                else
                    rmdir "$BOOT_MNT" 2>/dev/null || true
                    BOOT_MNT=""
                fi
            fi
        fi
        if [ -n "$BOOT_MNT" ] && [ -d "$BOOT_MNT" ]; then
            return 0
        fi
        BOOT_MNT=""
        [ "$i" -lt $((SEED_WAIT - 1)) ] && sleep "$SEED_PAUSE"
    done
    return 1
}

# Write one seed file and read it back: put_seed NAME TEXT. Returns 1 if it is not there as written.
put_seed() {
    local name="$1" text="$2"
    printf '%s\n' "$text" | "${WRITE[@]}" "$BOOT_MNT/$name" >/dev/null 2>&1 || return 1
    sync
    printf '%s\n' "$text" | cmp -s - "$BOOT_MNT/$name"
}

boot_unmount() {
    if [ "$OS" = "Darwin" ]; then
        diskutil unmount "${DEV}s1" >/dev/null 2>&1 || true
    else
        sudo umount "$BOOT_PART" >/dev/null 2>&1 || true
        [ "$BOOT_TMP" -eq 1 ] && rmdir "$BOOT_MNT" 2>/dev/null || true
    fi
}

# The whole step. Reads WIFI_SSID, WIFI_SEED_TEXT, ACCOUNT_FILE, ACCOUNT_SEED_TEXT, ACCOUNT_NAME.
# Sets SEED_WIFI and SEED_ACCOUNT to "written", "not asked" or "FAILED". Returns 1 if any failed.
write_seeds() {
    local failed=0
    SEED_WIFI="not asked"; SEED_ACCOUNT="not asked"
    [ -n "$WIFI_SSID" ] && SEED_WIFI="FAILED"
    [ -n "$ACCOUNT_FILE" ] && SEED_ACCOUNT="FAILED"
    if [ "$SEED_WIFI" = "not asked" ] && [ "$SEED_ACCOUNT" = "not asked" ]; then
        return 0
    fi
    sync
    if ! boot_mount; then
        log_error "Could not mount the boot partition (${DEV}s1) after ${SEED_WAIT} s."
        log_error "The image is on the card, but without the Wi-Fi settings and the account."
        return 1
    fi
    if [ -n "$WIFI_SSID" ]; then
        if put_seed wifi-seed.conf "$WIFI_SEED_TEXT"; then
            SEED_WIFI="written"
            log_info "Wrote wifi-seed.conf (network '$WIFI_SSID') and read it back."
        else
            log_error "wifi-seed.conf is not on the card as written."; failed=1
        fi
    fi
    if [ -n "$ACCOUNT_FILE" ]; then
        if put_seed account-seed.lua "$ACCOUNT_SEED_TEXT"; then
            SEED_ACCOUNT="written"
            log_info "Wrote account-seed.lua (device '$ACCOUNT_NAME') and read it back."
        else
            log_error "account-seed.lua is not on the card as written."; failed=1
        fi
    fi
    sync
    boot_unmount
    return "$failed"
}
