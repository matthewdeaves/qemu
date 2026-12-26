#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# All R300 tests, after a build of ppc-softmmu: run.sh [builddir]
# The portable ones are meson tests (suite r300); the rest need Metal.
set -e
here=$(cd "$(dirname "$0")" && pwd)
B=$(cd "${1:-$here/../../build}" && pwd)
"$B/pyvenv/bin/meson" test -C "$B" --suite r300 --print-errorlogs
if [ "$(uname -s)" = Darwin ]; then
    "$here/metal.sh" "$B"
fi
echo "all R300 tests passed"
