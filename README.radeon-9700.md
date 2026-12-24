# The radeon-9700 branch

QEMU plus an **ATI Radeon 9700 PRO** for the `mac99` machine: Mac OS X's own ATI
drivers run it unmodified, giving OpenGL, Quartz Extreme and Core Image, with the
card's 3D engine translated to Metal on the host. It also carries the PowerMac
**Screamer** sound chip and a few Cocoa and PowerPC fixes.

It is a short series of commits on a QEMU release tag, rebased onto each new
release; it is now on QEMU v11.2.0. [QemuMac](https://github.com/matthewdeaves/QemuMac) builds it
(`./install-deps.sh`, the Radeon choice) and turns the card on with
`DISPLAY_GPU="radeon9700"`.

## What the commits add

| Area | Files |
|---|---|
| The card: PCI, CP ring and PM4, GART, 2D, R300 3D | `hw/display/ppc_mac_gpu*.{c,h,m}`, `hw/display/r300/`, `include/hw/display/ppc_mac_gpu*.h` |
| AGP capability and GART on the host bridge | `hw/pci-host/uninorth.c` |
| Screamer sound | `hw/audio/screamer.c`, `hw/misc/macio/macio.c` |
| Cocoa: window sized to the guest, no crash on guest shutdown | `ui/cocoa.m` |
| PowerPC: host-FPU fast path, inline FPRF, inline lmw/stmw, inline lfs/stfs conversion | `target/ppc/` |
| Offline tests for the 3D translation | `tests/r300/` |

More performance work on the card: the texture cache now validates per-page
against VRAM write generation (rehash only the pages a bound texture actually
had written, not the whole chain), per-draw Metal lookups (pixel-format
alignment, sampler states, texture cache scan) are cached instead of
recomputed, a repeated vertex index is transformed once per draw instead of
once per occurrence, and the vertex-program interpreter decodes each
instruction once per draw instead of once per vertex (~2x on the
interpreter). 2D blits from system RAM go a page at a time. Bring-up and
rate logging are off by default; set `PPCGPU_DIAG`, `PPCGPU_RATE` or
`R300_DRAWLOG` to get them back.

The device sources came from
[linuxkid473/poweremu-qemu](https://github.com/linuxkid473/poweremu-qemu) (branch
`r300`), itself built on [Spartan0285/PowerEmu](https://github.com/Spartan0285/PowerEmu),
and Screamer from UTM's QEMU. Commit authors are kept.

## Testing

```bash
tests/r300/run.sh          # macOS: vertex programs, MSL translation (compiled by Metal), formats, raster
```

A real check is a Tiger guest with the card: System Profiler shows "ATI Radeon 9700
Pro" with Quartz Extreme and Core Image *Supported*. QemuMac's
`tests/ci/macos-radeon-build.sh` builds this branch, runs the tests above and boots
the card.

### Panther guests

Mac OS X 10.3.0 can use its existing ATI driver with the Radeon 9700 device.
The desktop and stock Chess application have been tested on Apple Silicon
with the Metal backend, without installing replacement guest drivers.

Panther also needs the boot firmware to describe the full PCI memory window.
The OpenBIOS image used by QemuMac's Radeon configuration advertises only
256 MB, while the emulated host bridge implements 1 GB. With a 128 MB Radeon,
the card's register BAR falls outside that advertised range and Panther's
driver cannot map it.

Prepend this Forth to the existing Radeon `boot-command`, before its card
properties and `init-program go`, to advertise `0x80000000`–`0xbfffffff`:

```forth
" /pci@f2000000" find-device
h# 01000000 encode-int h# 0 encode-int encode+
h# 0 encode-int encode+ h# f2000000 encode-int encode+
h# 0 encode-int encode+ h# 00800000 encode-int encode+
h# 02000000 encode-int encode+ h# 0 encode-int encode+
h# 80000000 encode-int encode+ h# 80000000 encode-int encode+
h# 0 encode-int encode+ h# 40000000 encode-int encode+
" ranges" property device-end
```

Join the lines with spaces when passing the command through `-prom-env`.
This is a boot firmware setting; it does not modify the guest filesystem.

## Moving to a new QEMU release

```bash
git fetch upstream --tags
git rebase --onto vX.Y.Z vOLD radeon-9700
ninja -C build qemu-system-ppc && tests/r300/run.sh
git push --force-with-lease origin radeon-9700
```

Conflicts come almost only from QEMU's own API changes (the console, audio,
qdev and vmstate APIs moved between 10.0 and 11.1; 11.2 moved more PowerPC
instructions to decodetree and prefixed target helpers, so write `HELPER(x)`,
not `helper_x`); the device's files are new and do not conflict. Debug switches are listed at the top of
`hw/display/ppc_mac_gpu.c` and in its `trace` property.

### Tiger texture colours and adjacent lightmaps (2026-09-27)

Q3 exposed separate failures: DXT uploads needed the VRAM/aperture byte order
and sampled BGRA component mapping, while an intermittent turquoise wall was
an overwritten uncompressed lightmap. The ZMASK clear used the maximum height
seen in earlier draws. Tiger Q3 draws with a 769-row guard extent but clears a
768-row depth buffer; the extra 4096-byte row landed in the next texture
allocation on subsequent launches. Clears now use the current clear scissor,
with sample count and VRAM bounds applied. The inclusive scissor convention
also matches Mesa's R300 register definitions and clear setup.

The 2D system-memory upload paths now share their source-endian conversion;
this is a separate consistency fix, not the cause of the clear overrun.
`tests/r300/run.sh` includes distinct-channel upload fixtures and a boundary
regression keeping the adjacent lightmap intact. The complete suite passed,
including Metal raster tests and cold/warm binary-archive tests. Repeated
Tiger Q3 demo runs with texture compression enabled retained correct wall
and floor colours after the clear fix. Host screenshots and diagnostic logs
are retained outside the repository; no game assets are included here.

Guest screenshot readback (qemu#7/#8) and Aleph One's Tiger GLSL software
fallback (qemu#10) remain separate open problems.
