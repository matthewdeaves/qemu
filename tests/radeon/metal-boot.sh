#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Boot a Mac OS disk with the Radeon on Metal, take pictures, stop by itself.
#   metal-boot.sh QEMU_DIR FIRMWARE_DIR DISK.qcow2 OUT_DIR \
#       [SECONDS] [none|cocoa]
# QEMU_DIR is the folder scripts/radeon-package.sh makes; FIRMWARE_DIR is
# roms/radeon of QemuMac.  DISK is opened read only: the guest writes to an
# overlay that is removed at the end.  No network.  Stops after SECONDS (600).
set -eu

[ $# -ge 4 ] || { sed -n '3,9p' "$0"; exit 2; }
qemu=$1 fw=$2 disk=$3 out=$4 secs=${5:-600} display=${6:-none}
. "$(dirname "$0")/boot-common.sh"
boot_setup
boot_start -display "$display" -serial none

t=0
while [ "$t" -lt "$secs" ]; do
    sleep 15
    t=$((t + 15))
    if ! kill -0 "$pid" 2>/dev/null; then
        pid=
        echo "$t s: QEMU ended by itself" | tee -a "$out/run.txt"
        tail -5 "$out/qemu.log"
        exit 1
    fi
    boot_shot "$(printf '%04d' "$t")"
    cpu=$(ps -o time= -p "$pid" | tr -d ' ')
    echo "$t s: processor time $cpu" >> "$out/run.txt"
done
sleep 5                         # for the last picture
echo "stopped after $secs s" | tee -a "$out/run.txt"
