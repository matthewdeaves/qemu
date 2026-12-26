#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The VRAM dirty log is folded without a display.

r300_vram_fold() ran only from the display update.  With -display none
there is none: every page written once stayed dirty, so every mipmapped or
16 bit texture was hashed again at every draw (Quake 2 at half speed until
a screendump was taken).

Extracts the real write generation functions from hw/display/ppc_mac_gpu.c
and runs them over a stubbed dirty log and clock.

Run: python3 tests/r300/test_vram_fold.py
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'hw/display/ppc_mac_gpu.c').read_text()

define = next(x for x in source.splitlines()
              if x.startswith('#define R300_VRAM_FOLD_US '))
start = source.index('static uint32_t r300_vram_write_gen(')
end = source.index('static void r300_drawlog_draw(', start)
code = source[start:end]
assert 'static void r300_tex_generations(' in code, 'update this slice'

# the draw asks for the generations with the lock held
render = source[source.index('s->renderer && s->renderer->draw_r300'):]
assert render.index('bql_lock();') < render.index('r300_tex_generations(')

stub = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGES 256
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define g_free free
#define DIRTY_MEMORY_VGA 0
#define R300_TEX_HASH_MAX_PAGES 128
#define R300_NUM_TEX_UNITS 16

typedef uint64_t ram_addr_t;
typedef int MemoryRegion;
typedef struct { bool dirty[PAGES]; } DirtyBitmapSnapshot;
typedef struct {
    MemoryRegion vram;
    uint64_t vram_size;
    uint32_t *vram_page_gen, vram_gen;
    int64_t vram_fold_us;
} PPCMacGPUState;
typedef struct {
    bool bound, host_data;
    uint32_t gpu_addr, size_bytes, write_gen, gen_now;
    uint16_t npages;
    uint32_t page_gen[R300_TEX_HASH_MAX_PAGES];
} R300TexDesc;
typedef struct { R300TexDesc tex[R300_NUM_TEX_UNITS]; } R300DrawPacket;

static bool dirty[PAGES];
static int folds;
static int64_t now_us = 1000000;

static int64_t g_get_monotonic_time(void) { return now_us; }
static ram_addr_t memory_region_get_ram_addr(MemoryRegion *mr) { return 0; }
static bool physical_memory_get_dirty_flag(ram_addr_t a, int client)
{
    return dirty[a >> 12];
}
static DirtyBitmapSnapshot *memory_region_snapshot_and_clear_dirty(
    MemoryRegion *mr, uint64_t addr, uint64_t size, int client)
{
    DirtyBitmapSnapshot *snap = malloc(sizeof(*snap));

    memcpy(snap->dirty, dirty, sizeof(dirty));
    memset(dirty, 0, sizeof(dirty));
    folds++;
    return snap;
}
static bool memory_region_snapshot_get_dirty(MemoryRegion *mr,
                                             DirtyBitmapSnapshot *snap,
                                             uint64_t addr, uint64_t size)
{
    for (uint64_t p = addr >> 12; p <= (addr + size - 1) >> 12; p++) {
        if (snap->dirty[p]) {
            return true;
        }
    }
    return false;
}
'''

checks = r'''
int main(void)
{
    static uint32_t gens[PAGES];
    static R300DrawPacket pkt;
    PPCMacGPUState s = {
        .vram_size = PAGES * 4096, .vram_page_gen = gens, .vram_gen = 1,
    };
    R300TexDesc *td = &pkt.tex[0];

    td->bound = true;
    td->gpu_addr = 4 * 4096;
    td->size_bytes = 4 * 4096;

    /* uploaded once, and no display ever refreshes */
    dirty[4] = dirty[5] = dirty[6] = dirty[7] = true;
    r300_tex_generations(&s, &pkt);
    assert(td->write_gen && "a texture written once is known to the cache");
    assert(td->npages == 4 && td->page_gen[0] != UINT32_MAX);
    assert(folds == 1);

    /* written again at once: unknown until the next fold, so hashed */
    uint32_t first = td->write_gen;
    now_us += 1000;
    dirty[5] = true;
    r300_tex_generations(&s, &pkt);
    assert(folds == 1 && "the log is not cleared at every draw");
    assert(!td->write_gen && td->page_gen[1] == UINT32_MAX);
    assert(td->page_gen[0] == first);

    /* a refresh interval later that write has a newer generation */
    now_us += 30000;
    r300_tex_generations(&s, &pkt);
    assert(folds == 2 && td->write_gen > first);
    assert(td->page_gen[1] == td->write_gen && td->page_gen[0] == first);

    /* a display that just folded spares the draw its own */
    now_us += 30000;
    r300_vram_fold(&s);
    now_us += 1000;
    r300_tex_generations(&s, &pkt);
    assert(folds == 3);

    puts("VRAM dirty log folded without a display: PASS");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='vram-fold-',
                                 dir=Path(__file__).parent) as tmp:
    c = Path(tmp) / 'test.c'
    binary = Path(tmp) / 'test'
    c.write_text(stub + define + '\n' + code + checks)
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
        '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-Wno-unused-function',
        str(c), '-o', str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)
