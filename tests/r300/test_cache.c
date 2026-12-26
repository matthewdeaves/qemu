/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * A guest can upload programs without end; what is kept of their
 * translations must have a bound.  No GPU needed.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../hw/display/r300/r300_us.h"

static uint32_t rnd(void)
{
    static uint32_t x = 2463534242u;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

/* The registers a translation reads: first address, how many. */
static const struct {
    uint32_t addr, n;
} read_by[] = {
    { 0x4600, 1 },      /* US_CONFIG */
    { 0x4608, 1 },      /* US_CODE_OFFSET */
    { 0x4610, 4 },      /* US_CODE_ADDR */
    { 0x46A4, 4 },      /* US_OUT_FMT */
    { 0x4E38, 4 },      /* RB3D_COLORPITCH */
    { 0x4620, 32 },     /* US_TEX_INST */
    { 0x46C0, 64 }, { 0x47C0, 64 }, { 0x48C0, 64 }, { 0x49C0, 64 },
    { 0x4104, 1 },      /* TX_ENABLE */
    { 0x4400, 16 },     /* TX_FILTER0 */
    { 0x44C0, 16 },     /* TX_FORMAT1 */
    { 0x4540, 16 },     /* TX_OFFSET */
    { 0x4E00, 1 },      /* RB3D_CCTL */
    { 0x221C, 1 },      /* VAP_CLIP_CNTL */
};
#define READ_BY (sizeof(read_by) / sizeof(read_by[0]))

/*
 * What the cache gives must be what a translation now would give, after any
 * one register has changed: a register left out of the key shows here.
 */
static void same_as_fresh(void)
{
    static R300State st;
    R300FSDesc d;
    unsigned texts = 0;

    for (unsigned round = 0; round < 40; round++) {
        r300_state_reset(&st);
        for (unsigned r = 0; r < READ_BY; r++) {
            for (unsigned i = 0; i < read_by[r].n; i++) {
                r300_state_write(&st, read_by[r].addr + 4 * i, rnd());
            }
        }
        /* four nodes with texture reads and a few instructions each */
        r300_state_write(&st, 0x4600, 3);
        r300_state_write(&st, 0x4608, 0);
        for (unsigned i = 0; i < 4; i++) {
            r300_state_write(&st, 0x4610 + 4 * i,
                             i * 4 | 3 << 6 | i * 4 << 12 | 3 << 17);
        }
        for (unsigned i = 0; i < 32; i++) {
            r300_state_write(&st, 0x4620 + 4 * i,
                             (rnd() & 0x7FF) | (rnd() % 4) << 11 |
                             (1 + rnd() % 3) << 15);
        }
        r300_state_write(&st, 0x4104, 0xFFFF);
        memset(&d, -1, sizeof(d));

        for (unsigned step = 0; step < 60; step++) {
            unsigned r = step % READ_BY;
            /* mostly the slots the four short nodes use */
            uint32_t addr = read_by[r].addr +
                            4 * (rnd() % read_by[r].n % (step & 8 ? 8 : 32));
            const char *err, *want_err;
            uint32_t id;
            bool ow_ar;

            /* 0 to 2 lay out the nodes; random ones give no program */
            if (r > 2) {
                uint32_t flip = 1u << rnd() % 32;

                r300_state_write(&st, addr, r300_reg(&st, addr) ^
                                 (step & 16 ? rnd() : flip));
            }
            d.route[rnd() % 4] = (int)(rnd() % 8) - 1;

            const char *got = r300_us_msl_cached(&st, &d, &id, &ow_ar, &err);
            char *want = r300_us_to_msl(&st, &d, &want_err);

            assert(!got == !want);
            if (want) {
                assert(!strcmp(got, want));
                assert(ow_ar == !!strstr(want, "ow = ar"));
                texts++;
            }
            free(want);
        }
    }
    assert(texts > 1000);
    printf("fragment program cache: %u as translated afresh PASS\n", texts);
}

int main(void)
{
    static R300State st;
    R300FSDesc d;
    const char *err;
    const char *msl;
    uint32_t id, last_id = 0;
    bool ow_ar;

    r300_state_reset(&st);
    memset(&d, 0, sizeof(d));
    for (int i = 0; i < 32; i++) {
        d.route[i] = -1;
    }
    for (unsigned i = 0; i < R300_US_CACHE_MAX * 2 + 10; i++) {
        /* a different program every time: an ALU source address */
        r300_state_write(&st, 0x46C0, i);
        msl = r300_us_msl_cached(&st, &d, &id, &ow_ar, &err);
        assert(msl && id != last_id);
        last_id = id;
        assert(r300_us_cache_entries() <= R300_US_CACHE_MAX);
    }
    /* What was just translated is still there. */
    assert(r300_us_msl_cached(&st, &d, &id, &ow_ar, &err) == msl);
    assert(id == last_id);
    printf("fragment program cache: %u kept of %d PASS\n",
           r300_us_cache_entries(), R300_US_CACHE_MAX * 2 + 10);
    same_as_fresh();
    return 0;
}
