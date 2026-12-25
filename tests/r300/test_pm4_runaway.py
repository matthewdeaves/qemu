#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""
A type-0 run over the memory controller and ring registers is a stream read
from the middle of a packet.  It is logged once, with the three headers that
came before it; a driver's own writes are not.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'hw/display/ppc_mac_gpu.c').read_text()
pm4 = (ROOT / 'hw/display/r300/r300_pm4.h').read_text()

start = source.rindex('static void ppc_mac_gpu_pm4_runaway(')
code = source[start:source.index('\n}\n', start) + 3]
start = pm4.index('static inline uint32_t r300_pm4_packet_dw(')
length = pm4[start:pm4.index('\n}\n', start) + 3]

program = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define R200_MC_FB_LOCATION 0x0148
#define R200_CP_IB_BASE 0x0738
typedef struct PPCMacGPUState {
    int cp_ib_depth;
    struct { uint32_t cp_ib_base; } regs;
} PPCMacGPUState;
static char line[512];
static unsigned said;
static void qemu_log(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    vsnprintf(line, sizeof(line), f, ap);
    va_end(ap);
    said++;
}
''' + length + code + r'''
int main(void)
{
    PPCMacGPUState s = { .cp_ib_depth = 1, .regs = { 0x10748020 } };
    /* four whole packets, then a float where a header should be */
    uint32_t d[] = {
        0x000010e9, 0x1c,                       /* at 0 */
        0x000013d1, 0,                          /* at 2 */
        0x80000000,                             /* at 4 */
        0x000110ec, 0x00b405a0, 0,              /* at 5 */
        0x3f800000,                             /* at 8 */
    };
    /* a single register, a long upload to one register, a long run above */
    uint32_t fine[] = { 0x00000052, 0x3fffa000 | 0x881, 0x07ff1000 };

    for (unsigned i = 0; i < 3; i++) {
        ppc_mac_gpu_pm4_runaway(&s, &fine[i], 1, 0);
    }
    assert(said == 0);

    ppc_mac_gpu_pm4_runaway(&s, d, 9, 8);
    assert(said == 1);
    assert(strstr(line, "hdr=3f800000 regs=0000..fe00 at=8 of 9 depth=1 "
                        "ib=10748020;"));
    assert(strstr(line, "2:000013d1 4:80000000 5:000110ec"));

    ppc_mac_gpu_pm4_runaway(&s, d, 9, 8);
    assert(said == 1);                          /* once */
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / 'runaway.c'
    c.write_text(program)
    exe = str(Path(tmp) / 'runaway')
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) +
                   ['-std=gnu11', '-Wall', '-Werror', str(c), '-o', exe],
                   check=True)
    subprocess.run([exe], check=True)
print('ok')
