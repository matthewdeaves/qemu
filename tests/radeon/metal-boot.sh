#!/bin/sh
# Boot a Mac OS disk with the Radeon on Metal, take pictures, stop by itself.
#   metal-boot.sh QEMU_DIR FIRMWARE_DIR DISK.qcow2 OUT_DIR [SECONDS] [none|cocoa]
# QEMU_DIR is the folder scripts/radeon-package.sh makes; FIRMWARE_DIR is
# roms/radeon of QemuMac.  DISK is opened read only: the guest writes to an
# overlay that is removed at the end.  No network.  Stops after SECONDS (600).
set -eu

[ $# -ge 4 ] || { sed -n '2,7p' "$0"; exit 2; }
qemu=$1 fw=$2 disk=$3 out=$4 secs=${5:-600} display=${6:-none}
for f in "$qemu/bin/qemu-system-ppc" "$fw/openbios-ppc" "$disk"; do
    [ -r "$f" ] || { echo "cannot read $f" >&2; exit 1; }
done
disk=$(cd "$(dirname "$disk")" && pwd)/$(basename "$disk")
mkdir -p "$out"
tmp=$(mktemp -d /tmp/metalboot.XXXXXX)
pid=
cleanup() {
    [ -z "$pid" ] || kill "$pid" 2>/dev/null || :
    rm -f "$tmp/disk.qcow2" "$tmp/mon"
    rmdir "$tmp" 2>/dev/null || :
}
trap cleanup EXIT
trap 'exit 1' INT TERM

"$qemu/bin/qemu-img" create -q -f qcow2 -b "$disk" -F qcow2 "$tmp/disk.qcow2"
boot='" /pci@f2000000/QEMU,VGA@e" ['"'"'] find-device catch 0= if'
boot="$boot"' h# 8000000 encode-int " VRAM,totalsize" property'
boot="$boot"' " ATY,R300" encode-string " model" property'
boot="$boot"' " 113-A06500-124" encode-string " ATY,Rom#" property'
boot="$boot"' " 109-A06501-00" encode-string " ATY,Card#" property'
boot="$boot"' " 1.88" encode-string " ATY,Fcode" property'
boot="$boot"' device-end then init-program go'

# PPCGPU_RATE logs the card's rates; see the top of hw/display/ppc_mac_gpu.c
PPCGPU_RATE=${PPCGPU_RATE:-1} nice -n 15 "$qemu/bin/qemu-system-ppc" \
    -L "$fw" -L "$qemu/share/qemu" -M mac99,via=pmu -cpu 7400_v2.9 -m 768 \
    -g 1024x768x32 -vga none \
    -device "loader,addr=0x4000000,file=$fw/ppc-ndrvloader" \
    -prom-env "boot-command=$boot" -global uni-north-pci.agp-capable=on \
    -device ati-radeon-9700,addr=0e.0,vgamem_mb=128,romfile= \
    -audiodev none,id=a0 -global screamer.audiodev=a0 -nic none \
    -device usb-tablet -display "$display" -serial none \
    -monitor "unix:$tmp/mon,server=on,wait=off" \
    -drive "file=$tmp/disk.qcow2,format=qcow2,if=none,id=hd0" \
    -device ide-hd,bus=ide.0,unit=0,drive=hd0,bootindex=1 \
    > "$out/qemu.log" 2>&1 &
pid=$!
echo "monitor: $tmp/mon" > "$out/run.txt"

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
    shot=$(printf '%s/%04d.png' "$(cd "$out" && pwd)" "$t")
    printf 'screendump "%s" -f png\n' "$shot" | nc -U -w 2 "$tmp/mon" > /dev/null || :
    echo "$t s: processor time $(ps -o time= -p "$pid" | tr -d ' ')" >> "$out/run.txt"
done
echo "stopped after $secs s" | tee -a "$out/run.txt"
