#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The R300 tests that need Metal (macOS).  Run tests/r300/run.sh, which builds
# the portable ones first: this uses its test_us.
set -e
cd "$(dirname "$0")"
B=${1:-../../build}
# A genuine uninitialised read regresses silently on a fresh page, which is
# usually zero; macOS's malloc fills every new allocation when asked.
export MallocPreScribble=1
T=$B/tests/r300
R=../../hw/display/r300
SRC="$R/r300_state.c $R/r300_pvs.c $R/r300_us.c $R/r300_draw.c"
FRAMEWORKS="-fobjc-arc -framework Metal -framework Foundation"
# The two lists are meant to be split into words.
# shellcheck disable=SC2086
clang $FRAMEWORKS mslcheck.m -o "$T/mslcheck"
# shellcheck disable=SC2086
for t in test_zs test_fmt test_raster test_gpuvs; do
    clang -O1 $FRAMEWORKS $t.m $SRC -o "$T/$t"
done
# The cache counts its own references, as QEMU builds it: no ARC here.
clang -O1 -framework Metal -framework Foundation \
    test_archive.m "$R/r300_metal_cache.m" -o "$T/test_archive"
"$T/test_us" > "$T/qe.metal"
"$T/mslcheck" "$T/qe.metal"
"$T/test_zs"
"$T/test_fmt"
"$T/test_raster"
env -u PPCMAC_R300_CPU_VS "$T/test_gpuvs"
PPCMAC_R300_CPU_VS=1 "$T/test_gpuvs"
CACHE=$(mktemp -d "$T/archive.XXXXXX")
trap 'rm -rf "$CACHE"' 0
"$T/test_archive" "$CACHE"
"$T/test_archive" "$CACHE" --warm
