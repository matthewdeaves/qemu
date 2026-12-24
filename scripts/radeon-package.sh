#!/bin/sh
# Put the finished macOS build into a folder that runs without Homebrew:
#   scripts/radeon-package.sh DIR
# Needs dylibbundler.  Run from the source tree after make.
set -eu

out=$1
[ ! -e "$out" ] || { echo "$out exists already" >&2; exit 1; }
mkdir -p "$out/bin" "$out/share"
cp build/qemu-system-ppc build/qemu-img "$out/bin/"
cp -R pc-bios "$out/share/qemu"
cp COPYING LICENSE tests/radeon/metal-boot.sh "$out/"
{
    echo "Source: https://github.com/matthewdeaves/qemu commit $(git rev-parse HEAD)"
    echo "Libraries in libs/ come unchanged from these Homebrew packages:"
    brew list --versions
} > "$out/SOURCE.txt"

dylibbundler -b -cd -d "$out/libs" -p '@executable_path/../libs/' \
    -x "$out/bin/qemu-system-ppc" -x "$out/bin/qemu-img" < /dev/null

for f in "$out"/libs/* "$out/bin/qemu-img"; do
    codesign --force -s - "$f"
done
codesign --force -s - --entitlements accel/hvf/entitlements.plist \
    "$out/bin/qemu-system-ppc"

if otool -L "$out"/bin/* "$out"/libs/* | grep -E '^[[:space:]]+(/opt/homebrew|/usr/local)'; then
    echo "a library is still taken from Homebrew" >&2
    exit 1
fi
"$out/bin/qemu-system-ppc" --version
"$out/bin/qemu-img" --version
"$out/bin/qemu-system-ppc" -device help | grep ati-radeon-9700
