#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Put the finished macOS build into a folder that runs without Homebrew:
#   scripts/radeon-package.sh DIR
# Needs dylibbundler.  Run from the source tree after make.
set -eu

out=$1
log=$1.log
[ ! -e "$out" ] || { echo "$out exists already" >&2; exit 1; }
mkdir -p "$out/bin" "$out/share"
cp build/qemu-system-ppc build/qemu-img "$out/bin/"
cp -R pc-bios "$out/share/qemu"
cp COPYING LICENSE tests/radeon/boot-common.sh tests/radeon/metal-boot.sh \
    tests/radeon/quake-bench.sh tests/radeon/guest-bench.sh "$out/"
{
    echo "Source: https://github.com/matthewdeaves/qemu" \
        "commit $(git rev-parse HEAD)"
    echo "Libraries in libs/ come unchanged from these Homebrew packages:"
    brew list --versions
} > "$out/SOURCE.txt"

dylibbundler -b -cd -d "$out/libs" -p '@executable_path/../libs/' \
    -x "$out/bin/qemu-system-ppc" -x "$out/bin/qemu-img" < /dev/null

# Homebrew's SDL2 is a shell that opens SDL3 when the program starts; without it
# a window with an error waits for a click.  Nothing links to it, so it is not
# found above.
cp -L "$(brew --prefix sdl3)/lib/libSDL3.dylib" "$out/libs/"
chmod u+w "$out"/libs/*
install_name_tool -id '@executable_path/../libs/libSDL3.dylib' \
    "$out/libs/libSDL3.dylib"

# Every library is named by its place now.  Search paths left over are all the
# same one, which newer systems refuse.
for f in "$out"/bin/* "$out"/libs/*; do
    otool -l "$f" |
    awk '/LC_RPATH/ { r = 1 } r && $1 == "path" { print $2; r = 0 }' |
    while read -r path; do
        install_name_tool -delete_rpath "$path" "$f"
    done
done

for f in "$out"/libs/* "$out/bin/qemu-img"; do
    codesign --force -s - "$f"
done
codesign --force -s - --entitlements accel/hvf/entitlements.plist \
    "$out/bin/qemu-system-ppc"

homebrew='/opt/homebrew|/usr/local'
if otool -L "$out"/bin/* "$out"/libs/* |
    grep -E "^[[:space:]]+($homebrew)"; then
    echo "a library is still taken from Homebrew" >&2
    exit 1
fi

# Start a packed program; one that hangs is looked into and ended after 20 s.
limited() {
    "$@" &
    child=$!
    n=0
    while kill -0 "$child" 2> /dev/null; do
        if [ "$n" -ge 20 ]; then
            echo "hangs: $*" >&2
            sample "$child" 3 -mayDie >&2 || :
            kill -9 "$child"
            return 1
        fi
        n=$((n + 1))
        sleep 1
    done
    wait "$child"
}
limited "$out/bin/qemu-img" --version
limited "$out/bin/qemu-system-ppc" --version
limited env DYLD_PRINT_LIBRARIES=1 \
    "$out/bin/qemu-system-ppc" -device help > "$log" 2>&1 ||
    { cat "$log"; exit 1; }
grep ati-radeon-9700 "$log"
grep libSDL3 "$log"
if grep -E "$homebrew" "$log"; then
    echo "a library was loaded from Homebrew" >&2
    exit 1
fi
