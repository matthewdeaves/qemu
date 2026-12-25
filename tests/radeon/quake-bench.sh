#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Quake and Quake 2 timedemos on the Radeon; stops when the guest shuts down.
#   quake-bench.sh QEMU_DIR FIRMWARE_DIR DISK.qcow2 BENCH.dmg OUT_DIR \
#       [SECONDS] [none|cocoa]
# The first three are those of metal-boot.sh.  DISK is a Mac OS X 10.4 disk
# that logs in by itself and then runs /Volumes/BENCH/bench.sh.  BENCH.dmg is a
# raw disk image of volume BENCH: the games and guest-bench.sh as bench.sh.
# Both are opened read only.  OUT_DIR gets results.txt: each line of the guest
# with the host's time before it, so that a slow guest clock shows.  SHOTS=N
# takes a picture every N seconds (it costs speed).  Gives up after SECONDS
# (14400); the overlay is then kept as OUT_DIR/disk.qcow2.
# On macOS it refuses to start unless the sound output is muted.
set -eu

[ $# -ge 5 ] || { sed -n '3,13p' "$0"; exit 2; }
qemu=$1 fw=$2 disk=$3 bench=$4 out=$5 secs=${6:-14400} display=${7:-none}
[ -r "$bench" ] || { echo "cannot read $bench" >&2; exit 1; }
if [ "$(uname)" = Darwin ]; then
    muted=$(osascript -e 'output muted of (get volume settings)')
    [ "$muted" = true ] ||
        { echo "sound is not muted; not started" >&2; exit 1; }
fi

NICE=${NICE:-0}                # a measurement: not at low priority
. "$(dirname "$0")/boot-common.sh"
boot_setup
: > "$out/serial.log"
: > "$out/results.txt"
boot_start -display "$display" -serial "file:$out/serial.log" \
    -drive "file=$bench,format=raw,if=none,id=bench,snapshot=on" \
    -device ide-hd,bus=ide.0,unit=1,drive=bench

now() {
    perl -MTime::HiRes=time -e 'printf "%.2f", time'
}

# the whole lines of the serial log that are new, stamped with the host's time
seen=0
collect() {
    lines=$(wc -l < "$out/serial.log")
    while [ "$seen" -lt "$lines" ]; do
        seen=$((seen + 1))
        line=$(sed -n "${seen}p" "$out/serial.log" | tr -d '\r')
        echo "host=$(now) $line" | tee -a "$out/results.txt"
    done
}

start=$(date +%s)
t=0
last=0
while kill -0 "$pid" 2>/dev/null && [ "$t" -lt "$secs" ]; do
    sleep 1
    t=$(($(date +%s) - start))
    collect
    if [ "${SHOTS:-0}" -gt 0 ] && [ $((t - last)) -ge "${SHOTS:-0}" ]; then
        boot_shot "$(printf '%05d' "$t")"
        last=$t
    fi
done
collect

if kill -0 "$pid" 2>/dev/null; then
    boot_shot last
    sleep 5
    kill "$pid"
    wait "$pid" 2>/dev/null || :
    pid=
    mv "$tmp/disk.qcow2" "$out/disk.qcow2"
    echo "gave up after $t s; the guest's disk is $out/disk.qcow2" |
        tee -a "$out/run.txt"
    exit 1
fi
pid=
echo "the guest shut down after $t s" | tee -a "$out/run.txt"

# One number per run: the guest's frames per second of the host's time, that
# is, its fps times its run time over the host's between "begin" and "stop".
awk '{
    for (i = 3; i < NF; i++) {
        h = substr($1, 6)
        if ($i == "begin") b[$(i + 1)] = h
        if ($i == "stop") e[$(i + 1)] = h
        if ($i == "run") {
            n = $(i + 1); wall = substr($(i + 2), 6)
            if (match($0, /[0-9.]+ fps/) && e[n] > b[n])
                printf "%s host_fps=%.2f\n", n,
                    substr($0, RSTART, RLENGTH - 4) * wall / (e[n] - b[n])
        }
    }
}' "$out/results.txt" | tee "$out/fps.txt"
if ! grep -q ' end done' "$out/results.txt"; then
    mv "$tmp/disk.qcow2" "$out/disk.qcow2"
    echo "no 'end done' line; see ~/bench on $out/disk.qcow2" >&2
    exit 1
fi
