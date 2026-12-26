#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""
PPCMAC_PM4_DUMP: a command buffer that did not parse is summed up in the log
and written whole to the file; the first misses are the ones kept; without
the switch nothing is read at all.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "hw/display/ppc_mac_gpu.c").read_text()
start = source.index("#define PM4_CP_IB_BASE_HDR")
end = source.index("static struct {\n    bool valid, deferred;", start)
helpers = source[start:end]

program = r'''
#include <assert.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* the card reads these once; here each use asks */
#define PPCMAC_SW(id) getenv("PPCMAC_" #id)

typedef uint64_t hwaddr;
typedef struct { int unused; } PPCMacGPUState, PPCMacGPUCPReadTrace;
#define R200_CP_IB_BASE 0x0738
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define g_malloc malloc
#define g_free free
static struct { uint64_t ib_zero, ib_changed; } pm4_miss;
static double ppc_mac_gpu_log_time(void) { return 1.5; }
static bool ppc_mac_gpu_xlat_old(void) { return false; }
/* One pending look, run by hand. */
typedef struct { void (*cb)(void *); void *opaque; } QEMUTimer;
#define QEMU_CLOCK_REALTIME 0
#define g_new(type, n) ((type *)malloc(sizeof(type) * (n)))
static QEMUTimer timers[64];
static unsigned n_timers;
static QEMUTimer *timer_new_ms(int clock, void (*cb)(void *), void *opaque)
{
    (void)clock;
    timers[n_timers] = (QEMUTimer){ cb, opaque };
    return &timers[n_timers++];
}
static int64_t qemu_clock_get_ms(int clock) { (void)clock; return 0; }
static void timer_mod(QEMUTimer *t, int64_t at) { (void)t; (void)at; }
static void timer_free(QEMUTimer *t) { (void)t; }
static char logged[1 << 18];
static void qemu_log(const char *fmt, ...)
{
    va_list ap;
    size_t n = strlen(logged);
    va_start(ap, fmt);
    vsnprintf(logged + n, sizeof(logged) - n, fmt, ap);
    va_end(ap);
}
static uint32_t mem[0x1000];                    /* at 0x10000000 */
static unsigned reads;
static bool ppc_mac_gpu_read_dwords(PPCMacGPUState *s, uint32_t a,
    uint32_t *d, uint32_t n, PPCMacGPUCPReadTrace *t)
{
    (void)s; (void)t;
    uint32_t i = (a - 0x10000000u) / 4;
    reads++;
    if (a < 0x10000000u || i + n > ARRAY_SIZE(mem)) {
        return false;
    }
    memcpy(d, mem + i, n * 4);
    return true;
}
static bool ppc_mac_gpu_gart_translate(PPCMacGPUState *s, uint32_t a, hwaddr *p)
{ (void)s; *p = a - 0x10000000u + 0x200000; return true; }
static bool ppc_mac_gpu_agp_translate(PPCMacGPUState *s, uint32_t a, hwaddr *p)
{ (void)s; *p = a - 0x10000000u + 0x300000; return true; }
''' + helpers + r'''
int main(int argc, char **argv)
{
    PPCMacGPUState s = { 0 };
    uint32_t ring[3] = { PM4_CP_IB_BASE_HDR, 0x10000400, 16 };
    uint32_t *ib = mem + 0x100, copy[16];
    (void)argv;

    for (unsigned i = 0; i < ARRAY_SIZE(mem); i++) {
        mem[i] = 0x80000000u + i;
    }
    pm4_kick_sums(&s, ring, 3);
    pm4_wrote(0x300000, 4, "copy-out");
    ib[5] ^= 1;                                 /* as if written since */
    memcpy(copy, ib, sizeof(copy));
    pm4_ib_check(&s, 0x10000400, copy, 16, 9);
    if (argc > 1) {
        assert(!reads && !logged[0] && !pm4_miss.ib_changed);
        return 0;
    }
    assert(strstr(logged, "PM4 miss 1 t=1.50 base=10000400 size=16 offset=9 "
                          "hdr=80000109"));
    assert(strstr(logged, " CHANGED\n"));
    assert(strstr(logged, "aic=200000 agp=300000 read_by=agp DIFFER "
                          "device_wrote=copy-out at=300000 len=4"));
    assert(strstr(logged, "8 dwords before the buffer: 800000f8"));
    assert(pm4_miss.ib_changed == 1);

    memset(copy, 0, sizeof(copy));
    pm4_ib_check(&s, 0x10000800, copy, 16, 16); /* all zero, parses */
    assert(pm4_miss.ib_zero == 1 && strstr(logged, "zero=1"));
    assert(strstr(logged, "(not named by the ring)"));

    logged[0] = 0;
    for (int i = 0; i < 100; i++) {
        pm4_ib_check(&s, 0x10000400, ib, 16, 9);
    }
    assert(strstr(logged, "PM4 miss 60 ") && !strstr(logged, "PM4 miss 61 "));
    /* the first buffer, looked at again: one word has come since */
    assert(n_timers == 60);
    mem[0x100 + 7] = 0x000105bb;
    timers[0].cb(timers[0].opaque);
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="pm4-dump-") as tmp:
    c, binary = Path(tmp) / "t.c", Path(tmp) / "t"
    c.write_text(program)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", str(c), "-o", str(binary)], check=True)
    env = dict(os.environ)
    env.pop("PPCMAC_PM4_DUMP", None)
    subprocess.run([str(binary), "off"], check=True, env=env)
    dump = Path(tmp) / "dump.txt"
    env["PPCMAC_PM4_DUMP"] = str(dump)
    subprocess.run([str(binary)], check=True, env=env)
    text = dump.read_text()
    assert "MISS 1 base=10000400 size=16 offset=9\nPRE " in text
    assert "\nBUF      8: 80000108" in text and "\nPOST " in text
    assert "MISS 61 " not in text
    assert "LATER 1      5: " not in text       # as it was when run
    assert "LATER 1      7: 80000107 -> 000105bb\n" in text
    assert "LATER 1: 1 dwords changed after 20 ms\n" in text
print("PPCMAC_PM4_DUMP: PASS")
