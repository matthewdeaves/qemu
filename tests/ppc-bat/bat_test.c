/*
 * BAT translation and flush ranges, every block length the architecture has,
 * against the block described as a plain size.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <assert.h>
#include <stdio.h>

#ifndef BAT_ADDRESS
#define BAT_ADDRESS uint32_t
#endif
#include <stdint.h>
typedef BAT_ADDRESS target_ulong;
#include "../../target/ppc/bat.h"

/* BL is 0, 1, 3, 7 ... 0x7ff for 128 KB doubling up to 256 MB */
static void block(int order, uint32_t start)
{
    uint32_t size = 0x20000u << order;
    target_ulong bl = ((1u << order) - 1) << 2;
    target_ulong batu = start | bl | BATU32_VS | BATU32_VP;
    /* a real address with every bit of its own block number set */
    target_ulong batl = (0xfffe0000u & ~(size - 1)) | 0x2;
    target_ulong raddr, base, end;

    assert(ppc_bat_block_mask(batu) == size - 0x20000);

    uint32_t inside[] = { 0, 1, 0x1ffff, 0x20000, size / 2, size - 1 };
    for (unsigned i = 0; i < 6; i++) {
        uint32_t offset = inside[i] % size;
        raddr = 1;
        assert(ppc_bat_translate(batu, batl, false, start + offset, &raddr));
        assert(raddr == (batl & 0xfffe0000u) + offset);
    }
    /* one byte below and one past the block */
    raddr = 1;
    assert(!ppc_bat_translate(batu, batl, false,
                              (uint32_t)(start - 1), &raddr));
    assert(!ppc_bat_translate(batu, batl, false,
                              (uint32_t)(start + size), &raddr));
    assert(raddr == 1);

    /* each valid bit opens its own state only */
    target_ulong vs = start | bl | BATU32_VS;
    target_ulong vp = start | bl | BATU32_VP;
    assert(ppc_bat_translate(vs, batl, false, start, &raddr));
    assert(!ppc_bat_translate(vs, batl, true, start, &raddr));
    assert(ppc_bat_translate(vp, batl, true, start, &raddr));
    assert(!ppc_bat_translate(vp, batl, false, start, &raddr));
    assert(!ppc_bat_translate(start | bl, batl, false, start, &raddr));
    assert(!ppc_bat_translate(start | bl, batl, true, start, &raddr));

    /* 4 MB is 1024 pages: up to there page by page */
    enum ppc_bat_flush want = size > 0x400000 ? PPC_BAT_FLUSH_ALL
                                              : PPC_BAT_FLUSH_PAGES;
    for (int v = 1; v <= 3; v++) {
        base = end = 1;
        assert(ppc_bat_flush_range(start | bl | v,
                                   ppc_bat_block_mask(batu), 12,
                                   &base, &end) == want);
        assert(base == start);
        assert(end == (target_ulong)(base + size));
    }
    assert(ppc_bat_flush_range(start | bl, ppc_bat_block_mask(batu), 12,
                               &base, &end) == PPC_BAT_FLUSH_NOTHING);
}

static void store(void)
{
    /* BEPI and BRPN lose the bits inside the block, the rest stays */
    assert(ppc_bat_store_upper(0xfffe0000u | 0x1fff) == (0xf0000000u | 0x1fff));
    assert(ppc_bat_store_upper(0xfffe0000u) == 0xfffe0000u);
    assert(ppc_bat_store_upper(0x0001e000u) == 0);
    assert(ppc_bat_store_upper(0x80020006u) == 0x80000006u);
    assert(ppc_bat_store_lower(0xffffffffu, 0x1ffc) == 0xf000007bu);
    assert(ppc_bat_store_lower(0xffffffffu, 0) == 0xfffe007bu);
    assert(ppc_bat_store_lower(0x1234567au, 0x0004) == 0x1234007au);
}

int main(void)
{
    static const uint32_t starts[] = { 0x00000000u, 0x80000000u, 0xf0000000u };

    for (int order = 0; order <= 11; order++) {
        for (unsigned i = 0; i < 3; i++) {
            block(order, starts[i]);
        }
        /* a block that ends at the top of the address space */
        block(order, (uint32_t)0 - (0x20000u << order));
    }
    store();
    puts("BAT: PASS");
    return 0;
}
