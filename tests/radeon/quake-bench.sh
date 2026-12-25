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
# (14400).  Without an 'end done' the overlay is kept as OUT_DIR/disk.qcow2.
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
# A verbose boot: Tiger on this machine often panics early in a quiet one.
boot_start -display "$display" -serial "file:$out/serial.log" \
    -prom-env "boot-args=${BOOT_ARGS--v}" \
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

gaveup=
if kill -0 "$pid" 2>/dev/null; then
    boot_shot last
    sleep 5
    kill "$pid"
    wait "$pid" 2>/dev/null || :
    gaveup=1
    echo "gave up after $t s" | tee -a "$out/run.txt"
else
    echo "the guest shut down after $t s" | tee -a "$out/run.txt"
fi
pid=

# A Mac OS X 10.4 guest here has no serial port to write to, so its results are
# on its disk.  macOS can read them there.
res=$out/results.txt
if ! grep -q ' end done' "$res" && [ "$(uname)" = Darwin ]; then
    # A failure here must not lose the overlay, which is moved out below.
    # A shadow, not -readonly: journaled HFS+ mounts only where it can replay.
    "$qemu/bin/qemu-img" convert -O raw "$tmp/disk.qcow2" "$out/guest.raw" &&
        hdiutil attach -shadow "$tmp/shadow" -nobrowse -mountrandom "$tmp" \
            -imagekey diskimage-class=CRawDiskImage "$out/guest.raw" \
            > "$out/attach.txt" || echo "cannot read the guest's disk" >&2
    for m in "$tmp"/*; do
        [ -f "$m/Users/test/bench/results.txt" ] || continue
        cp "$m/Users/test/bench/results.txt" "$out/guest-results.txt"
        cp -R "$m/Users/test/bench/logs" "$out/"
        res=$out/guest-results.txt
    done
    for m in "$tmp"/*; do
        [ ! -d "$m" ] || hdiutil detach "$m" >/dev/null || :
    done
    rm -f "$out/guest.raw" "$tmp/shadow"
fi

# One number per run.  With the host's time on each line, it is the guest's
# frames per second of the host's time: its fps times its run time over the
# host's between "begin" and "stop".  From the guest's disk, where only the
# guest's time is known, that comes to the guest's fps.
awk '{
    h = $1 ~ /^host=/
    for (i = 2; i < NF; i++) {
        t = h ? substr($1, 6) : $1
        if ($i == "begin") b[$(i + 1)] = t
        if ($i == "stop") e[$(i + 1)] = t
        if ($i == "run") {
            n = $(i + 1); wall = substr($(i + 2), 6)
            if (match($0, /[0-9.]+ fps/) && e[n] > b[n])
                printf "%s %s=%.2f\n", n, h ? "host_fps" : "guest_fps",
                    substr($0, RSTART, RLENGTH - 4) * wall / (e[n] - b[n])
        }
    }
}' "$res" | tee "$out/fps.txt"

if ! grep -q ' end done' "$res"; then
    mv "$tmp/disk.qcow2" "$out/disk.qcow2"
    echo "no 'end done' line; see ~/bench on $out/disk.qcow2" >&2
    exit 1
fi
[ -z "$gaveup" ] || exit 1
