#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The guest half of quake-bench.sh: Quake and Quake 2 timedemos on Mac OS X
# 10.4.  It lives as bench.sh at the top of a second disk, volume BENCH, next
# to the folders Quakespasm (with id1) and Quake2 (with baseq2), the games of
# github.com/matthewdeaves/old-mac-quakespasm and old-mac-quake2.  The boot
# disk runs it after login.  Nothing here holds game data.
#
# It copies the games to the guest's own disk, runs every timedemo RUNS times
# in every mode, writes ~/bench/results.txt (and each line to the serial port,
# if there is one) and shuts down.  bench.conf beside it may set the variables
# below.

B=$(dirname "$0")
W="$HOME/bench"
MODES="640x480 1024x768"
RUNS=3
Q1DEMOS="demo1 demo2 demo3"
Q2DEMOS="demo1.dm2 demo2.dm2"
SETTLE=60               # seconds to let the desktop come to rest
LIMIT=1800              # seconds one run may take
SOFTWARE=no             # yes: also without a 3D card
SHUTDOWN=yes
# shellcheck source=/dev/null
[ -f "$B/bench.conf" ] && . "$B/bench.conf"

OUT="$W/results.txt"
rm -rf "$W"
mkdir -p "$W/logs" || exit 1
exec > "$W/bench.log" 2>&1

now() {
    perl -MTime::HiRes=time -e 'printf "%.2f", time'
}

say() {
    line="$(now) $*"
    echo "$line" >> "$OUT"
    for tty in /dev/cu.modem /dev/cu.printer; do
        [ -w "$tty" ] && printf '%s\r\n' "$line" > "$tty"
    done
}

finish() {
    say "end $*"
    sync
    [ "$SHUTDOWN" = yes ] &&
        osascript -e 'tell application "Finder" to shut down'
    exit 0
}

say "start modes=$MODES runs=$RUNS"
defaults -currentHost write com.apple.screensaver idleTime 0
sleep "$SETTLE"

if ! ditto "$B/Quakespasm" "$W/Quakespasm" ||
    ! ditto "$B/Quake2" "$W/Quake2"; then
    finish "cannot copy the games"
fi
rm -f "$W/Quakespasm/id1/config.cfg" "$W/Quakespasm/qconsole.log"
say "copied"

# stop PID: ask first, so that SDL gives the screen back
stop() {
    kill "$1" 2>/dev/null
    waited=0
    while kill -0 "$1" 2>/dev/null; do
        waited=$((waited + 1))
        [ $waited -gt 10 ] && kill -9 "$1" 2>/dev/null
        sleep 1
    done
}

# watch NAME PID LOG: wait for the timedemo's last line, then stop the game
watch() {
    say "begin $1"
    start=$(now)
    t=0
    result=
    while [ $t -lt $LIMIT ]; do
        sleep 2
        t=$((t + 2))
        result=$(grep 'frames.*seconds.*fps' "$3" 2>/dev/null | tail -1)
        [ -n "$result" ] && break
        kill -0 "$2" 2>/dev/null || break
    done
    end=$(now)
    say "stop $1"
    stop "$2"
    wait "$2" 2>/dev/null
    cp "$3" "$W/logs/$1.log" 2>/dev/null
    renderer=$(grep 'GL_RENDERER' "$3" 2>/dev/null | head -1)
    wall=$(perl -e "printf '%.1f', $end - $start")
    say "run $1 wall=$wall ${result:-NO RESULT} | ${renderer:-NO GL_RENDERER}"
    case "$renderer" in
    *[Ss]oftware*|*Generic*|'')
        [ "$SOFTWARE" = yes ] || finish "NO 3D CARD" ;;
    esac
}

q1() {
    cd "$W/Quakespasm" || return
    rm -f qconsole.log id1/config.cfg
    ./Quakespasm.app/Contents/MacOS/quakespasm -nolauncher -basedir . \
        -nosound -condebug -fullscreen -noarchautoexec \
        +vid_width "${1%x*}" +vid_height "${1#*x}" +vid_vsync 0 \
        +timedemo "$2" > /dev/null 2>&1 &
    watch "q1-$1-$2-$3" $! "$W/Quakespasm/qconsole.log"
}

q2() {
    cd "$W/Quake2" || return
    rm -rf "$HOME/.yq2"
    ./Quake2.app/Contents/MacOS/quake2 -nolauncher -nomachineoverlay \
        +set vid_fullscreen 1 +set vid_desktopfullscreen 0 +set vid_gamma 1 \
        +set gl_mode -1 +set gl_customwidth "${1%x*}" \
        +set gl_customheight "${1#*x}" +set gl_swapinterval 0 \
        +set s_initsound 0 +set logfile 2 +set timedemo 1 \
        +demomap "$2" > /dev/null 2>&1 &
    watch "q2-$1-$2-$3" $! "$HOME/.yq2/baseq2/qconsole.log"
}

for mode in $MODES; do
    for demo in $Q1DEMOS; do
        n=1
        while [ $n -le $RUNS ]; do
            q1 "$mode" "$demo" $n
            sleep 5
            n=$((n + 1))
        done
    done
    for demo in $Q2DEMOS; do
        n=1
        while [ $n -le $RUNS ]; do
            q2 "$mode" "$demo" $n
            sleep 5
            n=$((n + 1))
        done
    done
done
finish "done"
