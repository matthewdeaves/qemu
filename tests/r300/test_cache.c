/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * A guest can upload programs without end; what is kept of their
 * translations must have a bound.  No GPU needed.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../hw/display/r300/r300_us.h"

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
    printf("fragment program cache: %u kept of %u PASS\n",
           r300_us_cache_entries(), R300_US_CACHE_MAX * 2 + 10);
    return 0;
}
