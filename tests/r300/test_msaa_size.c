/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * A multisampled depth buffer keeps to r300_msaa_size: heights that are not
 * whole 8-row bands, widths that are not whole micro tiles, and sample
 * counts without a layout.  Each buffer is allocated at exactly the size
 * asked for, so that AddressSanitizer sees one byte too many.
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../hw/display/r300/r300_clear.h"
#include "../../hw/display/r300/r300_draw.h"

static uint32_t word(const uint8_t *p)
{
    uint32_t v;

    memcpy(&v, p, 4);
    return v;
}

/* every sample of every pixel has its own word, inside the buffer */
static void offsets_are_separate(uint32_t pitch, uint32_t rows, uint32_t ns,
                                 uint32_t bpp)
{
    uint64_t size = r300_msaa_size(pitch, rows, ns, bpp);
    uint8_t *used = calloc(size, 1);

    assert(used);
    for (uint32_t y = 0; y < rows; y++) {
        for (uint32_t x = 0; x < pitch; x++) {
            for (uint32_t k = 0; k < ns; k++) {
                uint32_t at = r300_msaa_offset(x, y, ns, pitch, bpp, k);

                assert((uint64_t)at + bpp <= size);
                assert(!used[at]);
                used[at] = 1;
            }
        }
    }
    free(used);
}

static void round_trip(uint32_t pitch, uint32_t rows, uint32_t ns,
                       bool rows_ns)
{
    uint64_t size = r300_msaa_size(pitch, rows, ns, 4);
    size_t words = size / 4, lines = (size_t)pitch * rows * (rows_ns ? ns : 1);
    uint32_t *was = malloc(size), *buf = malloc(size);

    assert(was && buf);
    for (size_t i = 0; i < words; i++) {
        was[i] = i * 2654435761u;
    }
    memcpy(buf, was, size);

    assert(r300_zs_convert((uint8_t *)buf, size, pitch, rows, ns, rows_ns,
                           true) == size);
    for (uint32_t y = 0; y < rows; y++) {
        for (uint32_t x = 0; x < pitch; x++) {
            for (uint32_t k = 0; k < ns; k++) {
                uint32_t at = r300_msaa_offset(x, y, ns, pitch, 4, k);
                size_t from = (size_t)(rows_ns ? y * ns + k : y) * pitch + x;

                assert(word((uint8_t *)buf + at) == was[from]);
            }
        }
    }

    assert(r300_zs_convert((uint8_t *)buf, size, pitch, rows, ns, rows_ns,
                           false) == size);
    assert(!memcmp(buf, was, lines * 4));
    if (!rows_ns) {
        /* the other samples' lines are cleared */
        for (size_t i = lines; i < lines * ns; i++) {
            assert(!buf[i]);
        }
    }
    free(was);
    free(buf);
}

static void refused(uint32_t pitch, uint32_t rows, uint32_t ns, uint64_t avail)
{
    uint8_t buf[64], was[64];

    memset(buf, 0x5A, sizeof(buf));
    memcpy(was, buf, sizeof(buf));
    for (int to_card = 0; to_card < 2; to_card++) {
        assert(!r300_zs_convert(buf, avail, pitch, rows, ns, true, to_card));
        assert(!memcmp(buf, was, sizeof(buf)));
    }
}

int main(void)
{
    static const uint32_t ns_with_layout[] = { 2, 4 };

    for (int i = 0; i < 2; i++) {
        uint32_t ns = ns_with_layout[i];

        /* 1696x1050, the height that wrote past the end */
        assert(r300_msaa_size(1696, 1050, ns, 4) == 1696ull * 1056 * ns * 4);
        round_trip(1696, 1050, ns, true);
        round_trip(1696, 1050, ns, false);
        for (uint32_t pitch = 1; pitch <= 13; pitch++) {
            for (uint32_t rows = 1; rows <= 19; rows++) {
                offsets_are_separate(pitch, rows, ns, 2);
                offsets_are_separate(pitch, rows, ns, 4);
                round_trip(pitch, rows, ns, true);
                round_trip(pitch, rows, ns, false);
            }
        }
        /* one byte short of the whole bands */
        refused(8, 1, ns, r300_msaa_size(8, 1, ns, 4) - 1);
        refused(0, 8, ns, 64);
        refused(8, 0, ns, 64);
        /* offsets are 32 bits */
        refused(16384, 1u << 20, ns, UINT64_MAX);
    }
    for (uint32_t ns = 0; ns <= 8; ns++) {
        if (ns != 2 && ns != 4) {
            assert(!r300_msaa_size(64, 64, ns, 4));
            assert(r300_msaa_offset(0, 0, ns, 64, 4, 0) == ~0u);
            refused(64, 64, ns, UINT64_MAX);
        }
    }
    /* a resolve of 8888: whole rows, one of every sample per line */
    assert(r300_resolve_src_end(64 * 4 * 2, 64, 3) == 3 * 64 * 4 * 2);
    /* 16bpp: 4 bytes a pixel run past the last row */
    assert(r300_resolve_src_end(64 * 2, 64, 3) == 2 * 64 * 2 + 64 * 4);
    assert(r300_resolve_src_end(64 * 4, 64, 0) == 0);
    puts("ok");
    return 0;
}
