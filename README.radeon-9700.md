<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The radeon-9700 branch

QEMU v11.2.0 with an **ATI Radeon 9700 PRO** for the Power Mac machines (`mac99`)
and the PowerMac **Screamer** sound chip. Mac OS X's own ATI drivers run the card
unmodified; its 3D engine is translated to Metal on the host.

| Host | What you get |
|---|---|
| macOS on Apple Silicon | Everything, 3D included |
| Linux, or an Intel Mac | The card with no 3D. Mac OS 9 runs; **Mac OS X does not reach the desktop with the card** (use `-vga std` instead). Sound and the PowerPC changes work. |

| Guest | With the card, Apple Silicon | With the card, Linux | Standard VGA |
|---|---|---|---|
| Mac OS 9.2 | desktop; 3D not tried | desktop | desktop |
| Mac OS X 10.3.0 Panther ([needs a step](#panther-guests)) | desktop, Chess | not tried | not tried |
| Mac OS X 10.4.11 Tiger | desktop, Quartz Extreme, Core Image, OpenGL games, Chess in 3D | stops at the grey start-up screen | desktop |

The cocoa window has not been tried by hand.  Leopard has not been tried. The `m68k` target (`q800`) has no change of its own;
QEMU emulates no Macintosh SE.

## Build

```bash
git clone -b radeon-9700 https://github.com/matthewdeaves/qemu.git
cd qemu
./configure --target-list=ppc-softmmu,m68k-softmmu
make -j"$(nproc)"          # macOS: PATH=/usr/bin:$PATH make -j"$(sysctl -n hw.ncpu)"
```

Linux needs the usual QEMU build packages (on Ubuntu: `build-essential git
python3-venv ninja-build pkg-config libglib2.0-dev libpixman-1-dev libslirp-dev
libsdl2-dev`). A Mac needs Apple's command line tools (`xcode-select
--install`), kept first in `PATH`, and from [Homebrew](https://brew.sh):

```bash
brew install libffi gettext glib pkg-config pixman ninja meson sdl2 libslirp
```

[QemuMac](https://github.com/matthewdeaves/QemuMac) does all of this and the
command line below: `./qemumac install --method radeon --location local`
(macOS only).

## Run by hand

The card needs three firmware files that are not in this repository:
`openbios-ppc` (patched to know the card), `ppc-ndrvloader` and `qemu_vga.ndrv`
(an NDRV is a Mac OS driver that the firmware hands to the guest).
They are free software, with their sources and checksums, in
[QemuMac's roms/radeon](https://github.com/matthewdeaves/QemuMac/tree/main/roms/radeon).
Only that OpenBIOS knows the card: with another the screen stays black and QEMU
says so. `-L` puts the folder first on the firmware search path. Panther needs
[one more step](#panther-guests). Then, with `FW` naming that folder and `disk.qcow2` your own installed system
(or add `-drive file=install.iso,format=raw,if=none,id=cd0,media=cdrom
-device ide-cd,bus=ide.0,unit=1,drive=cd0,bootindex=0` to install one):

```bash
FW=$HOME/QemuMac/roms/radeon
forth="\" /pci@f2000000/QEMU,VGA@e\" ['] find-device catch 0= if \
h# 8000000 encode-int \" VRAM,totalsize\" property \
\" ATY,R300\" encode-string \" model\" property \
\" 113-A06500-124\" encode-string \" ATY,Rom#\" property \
\" 109-A06501-00\" encode-string \" ATY,Card#\" property \
\" 1.88\" encode-string \" ATY,Fcode\" property \
device-end then init-program go"

build/qemu-system-ppc -L "$FW" \
  -M mac99,via=pmu -cpu 7400_v2.9 -m 1024 \
  -vga none -g 1024x768x32 \
  -device loader,addr=0x4000000,file="$FW/ppc-ndrvloader" \
  -prom-env "boot-command=$forth" \
  -global uni-north-pci.agp-capable=on \
  -device ati-radeon-9700,addr=0e.0,vgamem_mb=128,romfile= \
  -audiodev coreaudio,id=audio0 -global screamer.audiodev=audio0 \
  -netdev user,id=net0 -device sungem,netdev=net0 \
  -device pci-ohci,id=ohci -device usb-mouse,bus=ohci.0 -device usb-kbd,bus=ohci.0 \
  -drive file=disk.qcow2,format=qcow2,if=none,id=hd0 \
  -device ide-hd,bus=ide.0,unit=0,drive=hd0,bootindex=1
```

On Linux use `-audiodev pa,id=audio0` (or `alsa`, `sdl`). The card must come
before other PCI devices and sit at `addr=0e.0`, where the Forth looks for it.
To check in Tiger: System Profiler shows "ATI Radeon 9700 Pro" with Quartz
Extreme and Core Image *Supported*.

Without the card, on any host: replace the lines from `-vga none` to
`ati-radeon-9700` with `-vga std -g 1024x768x32`, and leave out `-L`.

### Properties

`-device help` also lists `ppc-mac-gpu`, the Radeon 9200 (RV280) model the
9700 is built on. It is not supported; use `ati-radeon-9700`.
The 9700 runs that model's code, so its log lines start `ppc-mac-gpu`, with
`r200` for the RV280's 3D engine or `r300` for the 9700's.

| Property | Default | Meaning |
|---|---|---|
| `ati-radeon-9700,vgamem_mb=N` | 128 | Video memory: a power of two, 8 to 256. The host allocates 16 MB more, which the guest cannot reach, for render targets placed in AGP memory |
| `ati-radeon-9700,host-aspect-modes=on` | off | Also offer modes shaped like a notched Mac screen |
| `ati-radeon-9700,biosrom=FILE` | none | A card ROM image to place at the start of video memory |
| `ati-radeon-9700,romfile=FILE` | none | PCI option ROM; give it empty (`romfile=`) as above |
| `uni-north-pci.agp-capable=on` | off | The main bridge offers AGP. Without it Apple's driver gives no 3D. |
| `screamer.audiodev=ID` | the default backend | Where the sound chip plays |

With Metal the compiled pipelines are kept in
`~/Library/Caches/QemuMac-radeon9700/pipelines`, at most 256 MB: past that the
ones unused longest are removed. The folder can be deleted at any time.

### Panther guests

Mac OS X 10.3.0 uses its existing ATI driver with the card. Its driver also
needs the firmware to describe the full PCI memory window: the OpenBIOS above
advertises only 256 MB, while the bridge implements 1 GB, so with a 128 MB card
the register BAR falls outside and Panther cannot map it. Put this Forth before
the card's own properties in `boot-command`, to advertise
`0x80000000`-`0xbfffffff`:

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

Join the lines with spaces when passing the command through `-prom-env`. It is a
firmware setting; it does not change the guest's disk.

## What changes for a machine without the card

The branch also changes things every PowerPC guest sees:

- **Every `mac99` and `g3beige` has the Screamer chip.** It uses the default audio
  backend; with none (`-nodefaults`) QEMU warns and is silent.
- **Every `mac99` has a 1 GB PCI memory window** on the Uni-North bridge, and
  OpenPIC and bridge reset fixes.
- **BATs (the CPU's block address translation registers) and segment registers
  are cleared on CPU reset**, and a BAT change on the hash MMU flushes the whole
  TLB.
- **Faster PowerPC code**: fadd, fmul, fmadd and their kin on the host's FPU when
  that gives the same result and the same FPSCR, the floating-point status (FI is computed only when the
  guest reads it), `lmw`/`stmw` inline, `lfs`/`stfs` conversion inline, FPRF
  inline, and on Arm hosts AltiVec on NEON. `PPCMAC_STRICT_FP=1` and
  `PPCMAC_VMX_HOST=0` switch the host paths off.
- **Cocoa**: a new guest mode gets a window of the guest's size until you size
  the window yourself, after which your size is kept; shutting a guest down does
  not crash.

## Known problems

| Problem | What to do |
|---|---|
| Mac OS X with the card and no Metal (every Linux host) stops at the grey start-up screen. Tiger's log goes quiet after a few thousand draws with the software renderer, which draws only textured quads; it was the same before the latest device fixes, and the cause is not known. | Use `-vga std` |
| The command ring or an indirect buffer can be lost, after which a game freezes (seen with long 3D sessions). QEMU prints `IB lost diag` or `RING lost diag`. | Restart the guest; see [the notes](docs/radeon/notes.md) |
| Tiger's System Profiler says VRAM (Total) 256 MB for a 128 MB card | Nothing seen to go wrong with it; see [the notes](docs/radeon/notes.md) |
| Mac OS 9's System Profiler calls the card "Built-in display card". | Cosmetic |
| The card offers no 800x600 mode: its pitch must be 832 pixels, and windows come out wrong | Use another size, or `-vga std` |
| Mac OS 9 starts at `-g`'s size and then changes to the size saved on its disk (standard VGA does the same). | Choose the size in the Monitors control panel |
| Guest screenshots of 3D content come out wrong | Take the picture on the host |
| Aleph One on Tiger falls back to software rendering with GLSL | Turn its shaders off |
| Sound input is not implemented | No recording in the guest |
| `savevm`/`loadvm` carries the card's registers and 3D state, not the host's textures and pipelines, and has been tested only by the qtests | Do not rely on it for a running 3D game |

## Debugging

Environment variables, all off by default. Those marked in the last column can
also be changed in a running machine from the monitor:
`qom-set /machine/peripheral/gpu trace PPCMAC_TEX_TRACE` (give the card
`id=gpu`; no quotes round the name). A minus sign switches it off again:
`qom-set /machine/peripheral/gpu trace -PPCMAC_TEX_TRACE`. The table is
`hw/display/ppc_mac_gpu_switches.h`; a test keeps this list equal to it.

| Name | Meaning | Not set | `trace` |
|---|---|---|---|
| `PPCMAC_FENCE_TRACE` | scratch register values the guest reads | off | yes |
| `PPCMAC_POLL_TRACE` | registers the guest is polling | off | yes |
| `PPCMAC_STALL_TRACE` | accesses before the guest stopped drawing | off | yes |
| `PPCMAC_TEX_TRACE` | each texture and 2D pixel format, once | off | yes |
| `PPCMAC_VP_TRACE` | vertex program inputs and results | off | yes |
| `PPCMAC_YUV_TRACE` | contents of YUV textures | off | yes |
| `PPCMAC_BLIT_LOG` | 2D copies, to /tmp/gpu_blit_* | off | yes |
| `PPCMAC_RATE` | frames and draws a second | off | yes |
| `PPCMAC_PM4_DUMP` | command buffers that did not parse: summary to the log, contents here | off | no |
| `PPCMAC_RT_LOAD` | 0: copy colour buffers back to guest memory without loading them | on | no |
| `PPCMAC_XLAT` | old: translate card addresses by trying one table, then the other | by range | no |
| `PPCMAC_SEQ_LOG` | every 2D rectangle in order, to /tmp/gpu_seq.log | off | yes |
| `PPCMAC_TEXDUMP` | textures to files in /tmp/texdump | off | yes |
| `PPCMAC_WINDOWS` | the guest's windows as their copies show them (2: every copy) | off | yes |
| `PPCMAC_DEBUG_LOG` | 1: every register access, to /tmp/gpu_all_access.log (slow) | off | no |
| `PPCMAC_DIAG` | diagnostics, and 3D draws to /tmp/gpu_3d_draws.log | off | no |
| `PPCMAC_SPOTLOG` | the first spot lights | off | no |
| `PPCMAC_TEXLOG` | each changed texture of the RV280 | off | no |
| `PPCMAC_TRACETEX` | fmt:w:h[:agp]: full state of draws sampling that texture | off | no |
| `PPCMAC_TRAFFIC` | how the guest reaches the card, once a second | off | no |
| `PPCMAC_ZCHECK` | check the depth buffer | off | no |
| `PPCMAC_ZDEBUG` | show depth decisions in the picture | off | no |
| `PPCMAC_R300_DRAWLOG` | file: one line per draw, at most 200000 | off | no |
| `PPCMAC_R300_DUMP` | path prefix: ring state and surfaces | off | no |
| `PPCMAC_R300_RINGDUMP` | file: the command ring | off | no |
| `PPCMAC_SCREAMER_DEBUG` | audio counters | off | no |
| `PPCMAC_WB_BE` | write fences and ring pointer back big-endian | little-endian | yes |
| `PPCMAC_ASYNC_FENCE` | 0: fences synchronous, 1: deferred | hybrid | no |
| `PPCMAC_CSQ` | queue count the guest reads: busy or idle | busy once after work | no |
| `PPCMAC_FENCE_WAIT_US` | how long a hybrid fence waits | 250 | no |
| `PPCMAC_NO_TILING` | 1: ignore surface tiling | tiling | no |
| `PPCMAC_R200_DIRECT` | 0: do not draw directly to VRAM (RV280) | direct | no |
| `PPCMAC_SPLIT` | 0: do not split large batches (RV280) | split | no |
| `PPCMAC_VERIFY_FETCH` | 1: check vertex fetches | off | no |
| `PPCMAC_VP` | 0: put vertex programs aside | on | no |
| `PPCMAC_VP_MAP` | order of colour inputs: 0, 1 or 2 | 2 | no |
| `PPCMAC_R300_CPU_VS` | run R300 vertex programs on the CPU | GPU | no |
| `PPCMAC_R300_SURFWATCH` | watch CPU access to a tiled surface | off | no |
| `PPCMAC_R300_SYNC` | no batching of draws | batched | no |
| `PPCMAC_SCREAMER_RING` | audio ring size in frames | 8192 | no |
| `PPCMAC_STRICT_FP` | 1: all floating point in softfloat | fast paths | no |
| `PPCMAC_VMX_HOST` | 0: AltiVec without the host's vector unit | host | no |

## Tests

```bash
tests/r300/run.sh                       # after a build: portable tests, then the Metal ones on a Mac
make check                              # QEMU's own, with the branch's unit and qtests
python3 tests/ppc-vmx/run.py --diff build/qemu-system-ppc   # needs clang, lld, llvm
python3 tests/ppc-fp/run.py build/qemu-system-ppc           # the same
tests/lint-changed.py --tidy build --analyze                # checkpatch, clang-tidy,
                                                            # cppcheck, shellcheck: our lines
python3 tests/mutants.py                                     # mutation score of the plain C; needs clang-19, mull
```

Code taken over from other projects is listed in
[docs/radeon/taken-over.txt](docs/radeon/taken-over.txt); lint judges only lines
this project wrote.

## Moving to a new QEMU release

Merge the release tag; history is not rewritten and nothing is force-pushed.

```bash
git remote add upstream https://gitlab.com/qemu-project/qemu.git   # once
git fetch upstream --tags
git checkout -b merge-vX.Y.Z radeon-9700
git merge vX.Y.Z
```

Conflicts come almost only from QEMU's own API changes (console, audio, qdev,
vmstate, PowerPC decode); the device's files are new and do not conflict. Then,
before merging the branch:

1. Build `ppc-softmmu` and `m68k-softmmu` on Linux and macOS with no warnings.
2. Set `RELEASE` in `tests/lint-changed.py` to the new tag's commit.
3. `make check`, `tests/r300/run.sh` and the two PowerPC differentials above.
4. Boot Mac OS 9 and Tiger, with the card on a Mac and with `-vga std`.
5. Point QemuMac's pinned Radeon commit at the result.

## Sources and licence

QEMU as a whole is GPL-2.0 ([COPYING](COPYING)), and most of what is added is
GPL-2.0-or-later, as its file headers say. The Screamer driver
(`hw/audio/screamer.c`, `include/hw/audio/screamer.h`) and
`hw/display/r300/r300_regnames.h` are MIT. Files that state no licence, some
tests among them, fall under [LICENSE](LICENSE): GPL-2.0-or-later. Commit
authors are kept.

- The card and the AGP bridge changes:
  [linuxkid473/poweremu-qemu](https://github.com/linuxkid473/poweremu-qemu)
  (branch `r300`), itself built on
  [Spartan0285/PowerEmu](https://github.com/Spartan0285/PowerEmu) and
  [ppcosxkvm](https://github.com/matthewdeaves/ppcosxkvm).
- Screamer: Mark Cave-Ayland's driver, from [UTM](https://github.com/utmapp/UTM)'s QEMU.
- Register names in `hw/display/r300/r300_regnames.h` follow
  [Mesa](https://gitlab.freedesktop.org/mesa/mesa)'s r300 register file (MIT).
