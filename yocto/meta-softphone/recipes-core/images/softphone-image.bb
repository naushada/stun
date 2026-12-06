SUMMARY = "Softphone image for the Raspberry Pi 3B (minimal: boot, SSH, Ethernet, USB audio)"
LICENSE = "MIT"

inherit core-image

IMAGE_FEATURES += "ssh-server-openssh package-management"

# DEVELOPMENT ONLY: root logs in over SSH with an empty password.
# Remove before a device is used for real.
EXTRA_IMAGE_FEATURES ?= "debug-tweaks"

# softphone: the SIP client, launcher and Wi-Fi helper. softphone-wifi: Wi-Fi on wlan0.
# kernel-modules brings the USB audio driver; alsa-utils gives arecord/aplay.
# vim, evtest and the tools below are for working on the device (bring-up and
# debugging); see yocto/SPEC.md section 3a. Keep them out of a production image.
IMAGE_INSTALL:append = " \
    kernel-modules \
    alsa-utils \
    vim \
    evtest \
    iproute2 \
    iw \
    rfkill \
    wireless-regdb-static \
    usbutils \
    i2c-tools \
    libgpiod-tools \
    userland \
    strace \
    tcpdump \
    ethtool \
    htop \
    less \
    openssh-sftp-server \
    tzdata \
    softphone \
    softphone-wifi \
    ca-certificates \
"

IMAGE_ROOTFS_EXTRA_SPACE = "524288"
IMAGE_FSTYPES = "wic.bz2"

# Fail the build on an fstab that would stop the boot (from the iot layer).
fstab_sanity_check () {
    fstab="${IMAGE_ROOTFS}/etc/fstab"
    [ -f "$fstab" ] || return 0
    if grep -qE '^[[:space:]]*/dev/(sd|mmcblk0p([5-9]|[1-9][0-9]))' "$fstab"; then
        bbfatal "fstab names a partition this image does not have: $fstab"
    fi
}
ROOTFS_POSTPROCESS_COMMAND:append = " fstab_sanity_check;"
IMAGE_POSTPROCESS_COMMAND:append = " fstab_sanity_check;"
