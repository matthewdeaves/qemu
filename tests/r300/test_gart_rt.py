#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""
A colour buffer in the guest's memory is copied back whole after each draw.
What the draw did not touch must come back as it was, or the copy writes over
whatever the guest keeps there (command buffers among it).
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "hw/display/ppc_mac_gpu.c").read_text()


def function(name):
    start = source.index("static bool %s(" % name)
    return source[start:source.index("\n}\n", start) + 3]


program = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* the card reads these once; here each use asks */
#define PPCMAC_SW(id) getenv("PPCMAC_" #id)

typedef uint64_t hwaddr;
typedef struct {
    struct { uint32_t mc_fb_location; } regs;
    uint64_t vram_size;
    int vram;
} PPCMacGPUState;
#define MIN(a, b) ((a) < (b) ? (a) : (b))
static uint8_t guest[4][0x1000], vram[0x4000];
static uint8_t *r200_agp_page(PPCMacGPUState *s, uint32_t a)
{
    (void)s;
    uint32_t n = (a - 0x10000000u) >> 12;
    return n < 4 ? guest[n] : NULL;
}
static void r200_agp_tc_flush(void) { }
static void *memory_region_get_ram_ptr(int *r) { (void)r; return vram; }
static FILE *pm4_dump_file(void) { return NULL; }
static void pm4_wrote(uint64_t p, uint32_t n, const char *w)
{ (void)p; (void)n; (void)w; }
enum { XK_DATA, XO_AGP_FIRST };
static bool ppc_mac_gpu_translate(PPCMacGPUState *s, uint32_t a, hwaddr *p,
                                  int kind, int order)
{ (void)s; (void)a; (void)p; (void)kind; (void)order; return false; }
''' + function("r300_read_raw") + function("r300_gart_rt_load") + \
    function("r300_write_raw_bulk") + r'''
int main(int argc, char **argv)
{
    PPCMacGPUState s = { .vram_size = sizeof(vram) };
    /* starts inside a page and ends inside another, as a surface may */
    const uint32_t base = 0x10000e80, len = 0x1400;
    uint8_t scratch[0x1400], before[sizeof(guest)];
    int load = argc < 2;
    unsigned lost = 0;

    (void)argv;
    for (unsigned i = 0; i < sizeof(guest); i++) {
        ((uint8_t *)guest)[i] = i * 7 + 1;
    }
    memcpy(before, guest, sizeof(guest));
    memset(scratch, 0, sizeof(scratch));
    assert(r300_gart_rt_load(&s, base, scratch, len));
    memset(scratch + 0x100, 0xee, 64);          /* all the draw covers */
    assert(r300_write_raw_bulk(&s, base, scratch, len));
    for (unsigned i = 0; i < sizeof(guest); i++) {
        unsigned off = i - 0xe80;
        uint8_t want = off >= 0x100 && off < 0x140 ? 0xee : before[i];
        lost += ((uint8_t *)guest)[i] != want;
    }
    printf("%u bytes of the guest's lost\n", lost);
    /* with PPCMAC_RT_LOAD=0 the old way must be seen to lose them */
    return load ? lost != 0 : lost == 0;
}
'''

with tempfile.TemporaryDirectory(prefix="gart-rt-") as tmp:
    c, binary = Path(tmp) / "t.c", Path(tmp) / "t"
    c.write_text(program)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror",
        str(c), "-o", str(binary)], check=True)
    env = dict(os.environ)
    env.pop("PPCMAC_RT_LOAD", None)
    subprocess.run([str(binary)], check=True, env=env)
    env["PPCMAC_RT_LOAD"] = "0"
    subprocess.run([str(binary), "off"], check=True, env=env)
print("copy of a colour buffer in guest memory keeps what was not drawn: PASS")
