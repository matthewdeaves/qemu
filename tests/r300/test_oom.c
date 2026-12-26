/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * No memory in the middle of a draw: the draw is refused.  r300_draw.c is
 * compiled here with allocations that can be made to fail, one at a time,
 * until a whole draw gets through without reaching the one that fails.
 */
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* The string builder keeps the real allocator: it ends the process. */
#include "../../hw/display/r300/r300_sb.h"

static unsigned alloc_count, alloc_fail;

static bool failing(void)
{
    return ++alloc_count == alloc_fail;
}

static void *test_malloc(size_t n)
{
    return failing() ? NULL : malloc(n);
}

static void *test_calloc(size_t n, size_t size)
{
    return failing() ? NULL : calloc(n, size);
}

static void *test_realloc(void *p, size_t n)
{
    return failing() ? NULL : realloc(p, n);
}

#define malloc test_malloc
#define calloc test_calloc
#define realloc test_realloc
#include "../../hw/display/r300/r300_draw.c"
#undef malloc
#undef calloc
#undef realloc

static R300State st;

static bool no_memory_read(void *o, uint32_t a, void *d, uint32_t l)
{
    return false;
}

static void load_state(void)
{
    FILE *f = fopen("qe_draw1_full.txt", "r");
    char line[256];
    int mode = 0;

    assert(f);
    r300_state_reset(&st);
    while (fgets(line, sizeof(line), f)) {
        unsigned a, v, i, d[4];
        float c[4];
        if (strstr(line, "PVS code")) {
            mode = 1;
        } else if (strstr(line, "PVS constants")) {
            mode = 2;
        } else if (mode == 0 && sscanf(line, " %x %x", &a, &v) == 2) {
            r300_state_write(&st, a, v);
        } else if (mode == 1 && sscanf(line, " %u: %x %x %x %x", &i, &d[0],
                                       &d[1], &d[2], &d[3]) == 5) {
            memcpy(&st.pvs_mem[i * 4], d, 16);
        } else if (mode == 2 && sscanf(line, " c%u %f %f %f %f", &i, &c[0],
                                       &c[1], &c[2], &c[3]) == 5) {
            memcpy(&st.pvs_mem[(512 + i) * 4], c, 16);
        }
    }
    fclose(f);
}

/* Fail allocation 1, 2, ... of this draw.  Returns how many it makes. */
static unsigned every_allocation(unsigned prim, unsigned n, unsigned poly_mode)
{
    R300Arrays none = { 0 };
    uint32_t ndw = 1 + 12 * n;
    uint32_t *d = calloc(ndw, sizeof(*d));
    unsigned k;

    assert(d);
    d[0] = (n << 16) | (3u << 4) | prim;
    /* corners of a square, over and over */
    for (unsigned i = 0; i < n; i++) {
        float xy[2] = { (i + 1) % 4 < 2 ? 0 : 256, i % 4 < 2 ? 0 : 256 };
        float v[4] = { xy[0], xy[1], 0, 1 };

        memcpy(&d[1 + 12 * i], v, sizeof(v));
        memcpy(&d[1 + 12 * i + 8], v, sizeof(v));
    }
    load_state();
    r300_state_write(&st, 0x4288, poly_mode);

    for (k = 1; ; k++) {
        R300DrawPacket p;
        const char *err = NULL;
        bool ok;

        alloc_count = 0;
        alloc_fail = k;
        ok = r300_draw_build(&st, &none, 0x35, d, ndw, no_memory_read, NULL,
                             &p, &err);
        alloc_fail = 0;
        if (ok) {
            assert(p.num_verts && p.msl);
            r300_draw_free(&p);
        } else {
            assert(err);
        }
        if (alloc_count < k) {
            assert(ok);
            break;
        }
    }
    free(d);
    return k - 1;
}

int main(void)
{
    /* triangles; enough of them that the vertex array grows more than once */
    printf("triangles %u\n", every_allocation(4, 300, 0));
    printf("lines %u\n", every_allocation(2, 300, 0));
    printf("points %u\n", every_allocation(1, 100, 0));
    /* quads drawn as outlines, then filled front and outlined back */
    printf("outlines %u\n", every_allocation(13, 40, 1 | 1 << 4 | 1 << 7));
    printf("mixed %u\n", every_allocation(4, 6, 1 | 1 << 4 | 2 << 7));
    return 0;
}
