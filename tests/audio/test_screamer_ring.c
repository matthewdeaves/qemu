/*
 * The copy from a Screamer TX DMA descriptor into the sample ring: every
 * write position, fill level, length and limit of a small ring.  The ring and
 * the guest buffer are allocated to size, so that AddressSanitizer sees a
 * byte too many.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../hw/audio/screamer_ring.h"

#define RING 8
#define BASE 0x1000

struct guest {
    const uint8_t *data;
    int len;
    int reads;
};

static void guest_read(void *opaque, uint64_t addr, void *dst, size_t len)
{
    struct guest *g = opaque;

    assert(addr >= BASE && addr - BASE + len <= (size_t)g->len);
    assert(len > 0);
    memcpy(dst, g->data + (addr - BASE), len);
    g->reads++;
}

static void one(int shift, uint32_t wpos, int used, int len, int max)
{
    uint8_t *ring = calloc(RING, 1 << shift);
    uint8_t *data = malloc(len ? len : 1);
    struct guest g = { data, len, 0 };
    int want = len >> shift;

    for (int i = 0; i < len; i++) {
        data[i] = i + 1;
    }
    if (want > RING - used) {
        want = used < RING ? RING - used : 0;
    }
    if (want > max) {
        want = max > 0 ? max : 0;
    }
    int got = screamer_ring_fill(ring, RING, shift, wpos, wpos - used, BASE,
                                 len, max, guest_read, &g);
    assert(got == want);
    /* one read, or two where the copy goes round the end of the ring */
    assert(g.reads == (want == 0 ? 0 : wpos % RING + want > RING ? 2 : 1));
    for (int i = 0; i < want << shift; i++) {
        unsigned at = (((wpos + (i >> shift)) % RING) << shift) +
                      (i & ((1 << shift) - 1));
        assert(ring[at] == data[i]);
    }
    int filled = 0;
    for (int i = 0; i < RING << shift; i++) {
        filled += ring[i] != 0;
    }
    assert(filled == want << shift);
    free(ring);
    free(data);
}

int main(void)
{
    /* the counters run for ever: also just before they wrap */
    static const uint32_t starts[] = { 0, 1000, 0xfffffff0u };

    for (int shift = 1; shift <= 2; shift++) {
        for (unsigned s = 0; s < 3; s++) {
            for (int w = 0; w < RING * 2; w++) {
                /* used > RING only from a damaged snapshot: copy nothing */
                for (int used = 0; used <= RING + 2; used++) {
                    for (int len = 0; len <= (RING + 2) << shift; len++) {
                        for (int max = 0; max <= RING + 1; max++) {
                            one(shift, starts[s] + w, used, len, max);
                        }
                    }
                }
            }
        }
    }
    puts("screamer ring: PASS");
    return 0;
}
