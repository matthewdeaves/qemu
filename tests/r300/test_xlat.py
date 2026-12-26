#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""
One translation for every reader and writer, chosen by the card's own range
registers.  Both tables map the same addresses to different pages; an entry
missing in the range's table is a failure, counted, never a try of the other.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'hw/display/ppc_mac_gpu.c').read_text()


def cut(begin, end):
    start = source.index(begin)
    return source[start:source.index(end, start)]


enums = cut('enum {                          /* who wants an address */',
            'static bool ppc_mac_gpu_translate(')
code = cut('typedef struct PPCMacGPUXlatTrace',
           'static uint32_t *ppc_mac_gpu_read_ib_via_gart')

program = r'''
#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* the card reads these once; here each use asks */
#define PPCMAC_SW(id) getenv("PPCMAC_" #id)

#define le32_to_cpu(x) (x)      /* the table below is in host order */
#define be32_to_cpu(x) (x)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MEMTX_OK 0
#define MEMTXATTRS_UNSPECIFIED 0
#define gpu_debug_log(...) ((void)0)
typedef uint64_t hwaddr;
typedef unsigned MemTxResult;
typedef int AddressSpace;
static AddressSpace address_space_memory, dma;
typedef struct PPCMacGPUState {
    struct {
        uint32_t aic_ctrl, aic_lo_addr, aic_hi_addr, aic_pt_base;
        uint32_t mc_agp_location, mc_fb_location;
    } regs;
    bool r300;
    uint32_t r300_aic_pt_base;
    int pci;
} PPCMacGPUState;
static AddressSpace *pci_get_address_space(int *p) { (void)p; return &dma; }
static hwaddr uninorth_get_agp_gart_base(void) { return 0x2000; }
static unsigned said;
static void qemu_log(const char *f, ...) { (void)f; said++; }
/* card's table at 0x1000, bridge's at 0x2000, four entries each */
static uint32_t table[2][4];
static MemTxResult address_space_read(AddressSpace *as, hwaddr a, int attrs,
                                      void *dst, unsigned len)
{
    (void)attrs;
    if (as == &dma) {                           /* the data itself */
        memset(dst, 0, len);
        return MEMTX_OK;
    }
    assert(len == 4 && (a >> 12) >= 1 && (a >> 12) <= 2);
    unsigned t = (a >> 12) - 1, i = (a & 0xfff) / 4;
    uint32_t v = i < 4 ? table[t][i] : 0;
    memcpy(dst, &v, 4);
    return MEMTX_OK;
}
''' + enums + code + r'''
int main(int argc, char **argv)
{
    bool old = argc > 1;
    PPCMacGPUState s = { .regs = {
        .aic_ctrl = 1, .aic_lo_addr = 0x10000000, .aic_hi_addr = 0x20003fff,
        .aic_pt_base = 0x1000,
        .mc_agp_location = 0x10001000,          /* 10000000..1000ffff */
        .mc_fb_location = 0x00ff0000,           /* 00000000..00ffffff */
    } };
    hwaddr p;
    (void)argv;

    table[0][0] = 0xa0000; table[0][1] = 0xa1000;
    table[1][0] = 0xb0000;                      /* no second AGP entry */

    /* both tables hold 10000000: the aperture decides, whoever asks */
    for (int order = XO_AGP_FIRST; order <= XO_AIC_FIRST; order++) {
        assert(ppc_mac_gpu_translate(&s, 0x10000004, &p, XK_DATA, order));
        assert(p == (old && order == XO_AIC_FIRST ? 0xa0004 : 0xb0004));
    }
    if (old) {
        assert(ppc_mac_gpu_translate(&s, 0x10001000, &p, XK_DATA,
                                     XO_AGP_FIRST) && p == 0xa1000);
        return 0;
    }
    assert(!said);
    /* missing in the AGP table: the card's table is not asked */
    for (int i = 0; i < 2; i++) {
        assert(!ppc_mac_gpu_translate(&s, 0x10001000, &p, XK_DATA,
                                      XO_AGP_FIRST));
    }
    assert(xlat_failed[XK_DATA] == 2 && said == 1);
    /* outside the AGP aperture, inside AIC's */
    s.regs.aic_lo_addr = 0x20000000;
    assert(ppc_mac_gpu_translate(&s, 0x20001008, &p, XK_COMMAND,
                                 XO_AGP_ONLY) && p == 0xa1008);
    /* the frame buffer has no system address: not a failure */
    assert(!ppc_mac_gpu_translate(&s, 0x00001000, &p, XK_SCRATCH,
                                  XO_AIC_FIRST));
    assert(!xlat_failed[XK_SCRATCH]);
    /* in no range */
    assert(!ppc_mac_gpu_translate(&s, 0x30000000, &p, XK_RPTR, XO_AIC_FIRST));
    assert(xlat_failed[XK_RPTR] == 1 && said == 2);
    /* a command read that runs into the hole reports failure */
    PPCMacGPUCPReadTrace t;
    uint32_t dst[8];
    assert(!ppc_mac_gpu_read_dwords(&s, 0x10000ff0, dst, 8, &t));
    assert(xlat_failed[XK_COMMAND] == 1);
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='xlat-') as tmp:
    c, binary = Path(tmp) / 't.c', Path(tmp) / 't'
    c.write_text(program)
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
        '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-Wno-unused-parameter',
        str(c), '-o', str(binary)], check=True)
    env = dict(os.environ)
    env.pop('PPCMAC_XLAT', None)
    subprocess.run([str(binary)], check=True, env=env)
    env['PPCMAC_XLAT'] = 'old'
    subprocess.run([str(binary), 'old'], check=True, env=env)
print('one translation by range: PASS')
