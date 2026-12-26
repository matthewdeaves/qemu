#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Only the rows of the frame that were written are swapped again.

Every refresh used to swap the whole frame and report all of it changed
(7 MB at 1680x1050), also for an idle desktop.

Extracts the real scan-out functions from hw/display/ppc_mac_gpu.c and runs
them over a stubbed dirty log.

Run: python3 tests/r300/test_scanout_rows.py
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'hw/display/ppc_mac_gpu.c').read_text()

define = next(x for x in source.splitlines()
              if x.startswith('#define SCANOUT_FULL_EVERY '))
start = source.index('static bool vram_written_since(')
end = source.index('static void ppc_mac_gpu_display_update(', start)
code = source[start:end]

stub = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PAGES 8
#define W 1024              /* one row is one page */
#define H PAGES
#define DIRTY_MEMORY_VGA 0

typedef uint64_t ram_addr_t;
typedef int MemoryRegion;
typedef int QemuConsole;
typedef struct {
    MemoryRegion vram;
    QemuConsole *con;
    uint32_t vram_page_gen[2 * PAGES], vram_gen;
    uint32_t scanout_gen, scanout_offset, scanout_count;
    uint8_t *shadow_buf;
    struct { uint32_t width, height, stride, offset; } disp;
} PPCMacGPUState;

static bool dirty[2 * PAGES];
static int updates, up_y, up_h, swapped;

static ram_addr_t memory_region_get_ram_addr(MemoryRegion *mr) { return 0; }
static bool physical_memory_get_dirty_flag(ram_addr_t a, int client)
{
    return dirty[a >> 12];
}
static void qemu_console_update(QemuConsole *con, int x, int y, int w, int h)
{
    updates++;
    up_y = y;
    up_h = h;
}
static void ppc_mac_gpu_bswap_line32(uint32_t *dst, const uint32_t *src,
                                     int width)
{
    swapped++;
    memcpy(dst, src, width * 4);
}
'''

checks = r'''
static void refresh(PPCMacGPUState *s, const uint8_t *vram, bool full)
{
    updates = swapped = 0;
    ppc_mac_gpu_scanout32(s, vram, full);
}

int main(void)
{
    static uint32_t vram[2 * PAGES * W], shadow[PAGES * W];
    PPCMacGPUState s = {
        .vram_gen = 1, .shadow_buf = (uint8_t *)shadow,
        .disp = { .width = W, .height = H, .stride = W * 4 },
    };

    refresh(&s, (uint8_t *)vram, true);
    assert(swapped == H && updates == 1 && up_y == 0 && up_h == H);

    /* nothing written: nothing swapped, nothing reported */
    refresh(&s, (uint8_t *)vram, false);
    assert(!swapped && !updates);

    /* a row written since the last fold */
    vram[3 * W] = 7;
    dirty[3] = true;
    refresh(&s, (uint8_t *)vram, false);
    assert(swapped == 1 && up_y == 3 && up_h == 1 && shadow[3 * W] == 7);

    /* two rows written and folded since (a draw folded them) */
    dirty[3] = false;
    s.vram_gen = 2;
    s.vram_page_gen[1] = s.vram_page_gen[5] = 2;
    refresh(&s, (uint8_t *)vram, false);
    assert(swapped == 2 && updates == 1 && up_y == 1 && up_h == 5);
    refresh(&s, (uint8_t *)vram, false);
    assert(!swapped && "a row is swapped once");

    /* a page flip shows other memory: all of it */
    vram[PAGES * W] = 9;
    s.disp.offset = PAGES * W * 4;
    refresh(&s, (uint8_t *)vram, false);
    assert(swapped == H && shadow[0] == 9);

    /* a write that left no mark is seen within SCANOUT_FULL_EVERY */
    vram[PAGES * W + 1] = 11;
    int n = 0;
    do {
        refresh(&s, (uint8_t *)vram, false);
        assert(++n <= SCANOUT_FULL_EVERY);
    } while (!swapped);
    assert(shadow[1] == 11);

    puts("only the written rows are swapped: PASS");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='scanout-rows-',
                                 dir=Path(__file__).parent) as tmp:
    c = Path(tmp) / 'test.c'
    binary = Path(tmp) / 'test'
    c.write_text(stub + define + '\n' + code + checks)
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
        '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter',
        str(c), '-o', str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)
