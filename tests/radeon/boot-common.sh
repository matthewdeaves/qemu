# SPDX-License-Identifier: GPL-2.0-or-later
# shellcheck shell=sh
# shellcheck disable=SC2154  # qemu, fw, disk and out are the caller's
# Shared by metal-boot.sh and quake-bench.sh; sourced, not run.  The caller
# sets $qemu (the folder scripts/radeon-package.sh makes), $fw (roms/radeon of
# QemuMac), $disk and $out.  The disk is opened read only: the guest writes to
# an overlay in $tmp.  No network, no sound.

boot_setup() {
    for f in "$qemu/bin/qemu-system-ppc" "$fw/openbios-ppc" "$disk"; do
        [ -r "$f" ] || { echo "cannot read $f" >&2; exit 1; }
    done
    disk=$(cd "$(dirname "$disk")" && pwd)/$(basename "$disk")
    mkdir -p "$out"
    tmp=$(mktemp -d /tmp/metalboot.XXXXXX)
    pid=
    talk=
    trap boot_cleanup EXIT
    trap 'exit 1' INT TERM
    "$qemu/bin/qemu-img" create -q -f qcow2 -b "$disk" -F qcow2 \
        "$tmp/disk.qcow2"
}

boot_cleanup() {
    [ -z "$talk" ] || kill "$talk" 2>/dev/null || :
    [ -z "$pid" ] || kill "$pid" 2>/dev/null || :
    exec 3>&-
    rm -f "$tmp/disk.qcow2" "$tmp/mon" "$tmp/in"
    rmdir "$tmp" 2>/dev/null || :
}

# boot_start [QEMU arguments]: start the machine with the Radeon
boot_start() {
    boot='" /pci@f2000000/QEMU,VGA@e" ['"'"'] find-device catch 0= if'
    boot="$boot"' h# 8000000 encode-int " VRAM,totalsize" property'
    boot="$boot"' " ATY,R300" encode-string " model" property'
    boot="$boot"' " 113-A06500-124" encode-string " ATY,Rom#" property'
    boot="$boot"' " 109-A06501-00" encode-string " ATY,Card#" property'
    boot="$boot"' " 1.88" encode-string " ATY,Fcode" property'
    boot="$boot"' device-end then init-program go'
    if [ "${CARD:-radeon}" = plain ]; then      # to try the scripts anywhere
        set -- -vga std "$@"
    else
        set -- -vga none \
            -device "loader,addr=0x4000000,file=$fw/ppc-ndrvloader" \
            -prom-env "boot-command=$boot" \
            -global uni-north-pci.agp-capable=on \
            -device ati-radeon-9700,addr=0e.0,vgamem_mb=128,romfile= "$@"
    fi

    # PPCMAC_RATE logs the card's rates; see hw/display/ppc_mac_gpu.c
    PPCMAC_RATE=${PPCMAC_RATE:-1} nice -n "${NICE:-15}" \
        "$qemu/bin/qemu-system-ppc" \
        -L "$fw" -L "$qemu/share/qemu" -M mac99,via=pmu -cpu 7400_v2.9 -m 768 \
        -g 1024x768x32 \
        -audiodev none,id=a0 -global screamer.audiodev=a0 -nic none \
        -device usb-tablet \
        -monitor "unix:$tmp/mon,server=on,wait=off" \
        -drive "file=$tmp/disk.qcow2,format=qcow2,if=none,id=hd0" \
        -device ide-hd,bus=ide.0,unit=0,drive=hd0,bootindex=1 \
        "$@" > "$out/qemu.log" 2>&1 &
    pid=$!
    echo "monitor: $tmp/mon" > "$out/run.txt"

    # One line to the monitor for the whole run: a caller that hangs up in the
    # middle of a slow picture leaves the monitor without an answer for the
    # next.
    n=0
    until [ -S "$tmp/mon" ]; do
        n=$((n + 1))
        [ "$n" -le 60 ] || { echo "QEMU opened no monitor" >&2; exit 1; }
        sleep 1
    done
    mkfifo "$tmp/in"
    nc -U "$tmp/mon" < "$tmp/in" > "$out/monitor.log" 2>&1 &
    talk=$!
    exec 3> "$tmp/in"
    trap '' PIPE                # a dead monitor is a picture less, not the end
}

# boot_shot NAME: a picture of the screen as $out/NAME.png
boot_shot() {
    printf 'screendump "%s/%s.png" -f png\n' "$(cd "$out" && pwd)" "$1" >&3 ||
        :
}
