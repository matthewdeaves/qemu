<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# ati-radeon-9700: notes for a maintainer

## Lost ring and indirect-buffer reads (open)

Now and then, after long 3D use, every command-processor read from system memory
starts to fail and the guest's GPU work stops. Not reproduced on demand; the
cause is unknown.

- Leading idea: the mapping changes under the card (AIC or AGP registers, the
  page table's entries, or PCI bus mastering), not an address overflow, which
  was ruled out. A torn single PTE read does not fit: previously good addresses
  stay bad.
- `IB lost diag` / `RING lost diag` (five of each per run) say which path was
  taken. `path=aic/agp` with `data_read=1` and a non-zero `data_tx`: translation
  worked, check bus mastering and the physical page. `path=none`: each path
  gives its reason (`disabled`, `range`, `no-table`, `pte-read`, `zero-page`).
  Both report the last good read and the last 16 mapping-register changes.
- Known and left: the write-pointer handler advances the read pointer even after
  a failed read, so a batch is lost silently. Stall-and-retry needs a live
  reproduction to be checked against. PTE bit 0 is not enforced.

## GPU vertex programs

Ported from poweremu-qemu `e04e845`: `r300_pvs_to_msl()` translates vertex
programs to Metal.

- Points, lines, polygon mode, flat and two-sided colour, flow control,
  rectangle lists, bypass draws and AA resolves stay on the CPU interpreter
  (`PPCMAC_R300_CPU_VS=1` forces it everywhere).
- Vertex functions are compiled with safe math (the `_DX` and `_FF` opcodes need
  it); the pipeline archive key carries that policy, so an archive built with
  fast math is never used for them.
- `tests/r300/test_gpuvs.m` compares GPU and interpreter output; NaN matches
  only NaN, infinity only the same infinity.

## Texture upload byte order

Guest memory reaches the card in the aperture's byte order. Every upload path
(VRAM, GART or host data; raw, RGBA8 and DXT) must hand Metal the same order. A
path that did not gave a magenta cast to re-lit lightmap texels only; DXT had a
second fault in its component mapping.

## Depth clears

A clear covers the clear scissor, not the tallest draw seen: Quake III draws
with a 769-row guard band over a 768-row depth buffer, and the extra row landed
in the next texture.

## Quake benchmark

`tests/radeon/quake-bench.sh` runs Quake and Quake 2 timedemos with a package of
this tree and a Mac OS X 10.4 disk of your own. That disk logs in by itself and
a LaunchAgent in it runs `/Volumes/BENCH/bench.sh`, the script of a second disk
(`tests/radeon/guest-bench.sh` with the games beside it). Neither disk is in
this repository. The guest's clock may run slow, and `timedemo` counts guest
time, so `results.txt` carries the host's time before each line.
At the end `fps.txt` has one number for each run; compare the median of the
three runs of a demo and mode, A B A B. It is `host_fps`, the frames per second
of the host's time, when the guest's lines come over a serial port. Mac OS X
10.4 gave none here, so on macOS the script reads `~/bench` from the guest's
overlay and the number is `guest_fps`, by the guest's own clock.

## 256 MB in System Profiler

Tiger's System Profiler says VRAM (Total) 256 MB for a 128 MB card. The guest's
registry has `VRAM,totalsize` 128 MB and BAR0 (256 MB) is the same 128 MB
twice, one aperture after the other. A likely cause, untested: the card's
`HOST_PATH_CNTL` always reads with bit 23 set, which Linux names
`HDP_APER_CNTL` and takes to mean that the CPU reaches twice `CONFIG_APER_SIZE`
(here 2 x 128 MB). To try on a Mac with Metal: read the register without the
forced bit (`hw/display/ppc_mac_gpu.c`).

## Sound input

Sound input is not implemented; its DMA channel is stopped as soon as the guest
starts it, without transferring. The code carries an upstream note that this
stop is there to keep Mac OS 9 from freezing, not how the hardware behaves.

## The GART base of one Uni-North

The Uni-North AGP GART base is found through two file-wide variables in
`hw/pci-host/uninorth.c`, so it holds for one Uni-North machine per process.
`mac99` is the only user and there is one of it; a handle passed to the card
would change both devices and has not been needed.

## What three speed changes are worth

Measured 2026-12-25 on an x86-64 Linux host, in CPU time, with and without
each change and nothing else different.  Host figures, not guest frame rates.

| Change | How | Without | With |
| --- | --- | --- | --- |
| `lmw`/`stmw` expanded inline | `qemu-ppc` running 50 million `stmw`+`lmw` pairs of 18 registers; 9 runs each, median | 3.15 s | 0.69 s |
| A repeated vertex index transformed once | `r300_draw_build` on an indexed mesh, 6144 indices on 1089 vertices, the vertex program on the CPU; best of 9, 3 runs | 11.3 ms | 7.2 ms |
| Only the readable vertex constants copied | the same, 4 vertices and 8 constants; best of 9, 3 runs | 4.40 us | 4.26 us |

The second does nothing for a draw whose vertex program runs on the GPU.
