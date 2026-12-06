#!/bin/bash
# Runs inside the build container: sets up the build directory and runs bitbake.
# Adapted from the iot repository (yocto/entrypoint.sh).
set -eo pipefail

MACHINE="${MACHINE:-raspberrypi3-64}"
[ $# -gt 0 ] || set -- softphone-image

cd /home/builduser/yocto/poky
TEMPLATECONF="" . ./oe-init-build-env ../build

for layer in meta-openembedded/meta-oe meta-raspberrypi meta-softphone; do
    bitbake-layers add-layer "../$layer"
done

# BB_HASHSERVE="" and OEBasicHash match the hashes in the shared cache volume.
cat >> conf/local.conf <<CONF
DISTRO = "softphone-distro"
MACHINE = "$MACHINE"
ENABLE_UART = "1"
LICENSE_FLAGS_ACCEPTED += "synaptics-killswitch"
SSTATE_HARDLINK = "0"
INHERIT += "rm_work"
RM_OLD_IMAGE = "1"
BB_HASHSERVE = ""
BB_SIGNATURE_HANDLER = "OEBasicHash"
CONF

# Opt-in: the public mirror can leave the build hanging at its availability check.
if [ "${SSTATE_MIRROR:-}" = "1" ]; then
    echo 'SSTATE_MIRRORS += "file://.* http://sstate.yoctoproject.org/all/PATH;downloadfilename=PATH"' >> conf/local.conf
fi

# Limit parallel work to what the memory can hold.
mem_gb=$(awk '/MemTotal/{printf "%d", $2/1024/1024}' /proc/meminfo)
cpus=$(nproc)
bb=$(( mem_gb / 6 )); [ "$bb" -ge 1 ] || bb=1; [ "$bb" -le "$cpus" ] || bb=$cpus
pm=$(( mem_gb / 3 )); [ "$pm" -ge 1 ] || pm=1; [ "$pm" -le "$cpus" ] || pm=$cpus
{
    echo "BB_NUMBER_THREADS = \"${BB_NUMBER_THREADS:-$bb}\""
    echo "PARALLEL_MAKE = \"${PARALLEL_MAKE:--j$pm}\""
    if [ -r /proc/pressure/memory ]; then
        echo 'BB_PRESSURE_MAX_MEMORY = "5000"'
        echo 'BB_PRESSURE_MAX_CPU = "15000"'
    fi
} >> conf/local.conf

if [ "${YOCTO_SHELL:-}" = "1" ]; then
    exec bash
fi
exec bitbake "$@"
