/*
 * Block Address Translation arithmetic of the 32-bit hash MMU, as plain C so
 * that tests/ppc-bat/bat_test.c can run it on its own.  The includer declares
 * target_ulong.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef TARGET_PPC_BAT_H
#define TARGET_PPC_BAT_H

#include <stdbool.h>
#include <stdint.h>

#define BATU32_BEPIU            0xf0000000
#define BATU32_BEPIL            0x0ffe0000
#define BATU32_BEPI             0xfffe0000
#define BATU32_BL               0x00001ffc
#define BATU32_VS               0x00000002
#define BATU32_VP               0x00000001


#define BATL32_BRPN             0xfffe0000
#define BATL32_WIMG             0x00000078
#define BATL32_PP               0x00000003

/* The address bits that the block length field of an upper BAT leaves free */
static inline target_ulong ppc_bat_block_mask(target_ulong batu)
{
    return (batu << 15) & 0x0FFE0000UL;
}

/* What the upper and lower BAT hold after a write of the upper one */
static inline target_ulong ppc_bat_store_upper(target_ulong value)
{
    return (value & 0x00001FFFUL) |
        (value & ~0x0001FFFFUL & ~ppc_bat_block_mask(value));
}

static inline target_ulong ppc_bat_store_lower(target_ulong batl,
                                               target_ulong value)
{
    return (batl & 0x0000007B) |
        (batl & ~0x0001FFFF & ~ppc_bat_block_mask(value));
}

enum ppc_bat_flush {
    PPC_BAT_FLUSH_NOTHING,
    PPC_BAT_FLUSH_PAGES,        /* from *base up to but not including *end */
    PPC_BAT_FLUSH_ALL,
};

/*
 * What has to leave the TLB when the block of the upper BAT batu, with the
 * block mask of ppc_bat_block_mask(), changes.  *end wraps to 0 for a block
 * at the top of a 32-bit address space, so walk the pages with !=.
 */
static inline enum ppc_bat_flush
ppc_bat_flush_range(target_ulong batu, target_ulong mask, int page_bits,
                    target_ulong *base, target_ulong *end)
{
    /* A BAT that is valid for neither state has nothing cached to drop */
    if (!(batu & (BATU32_VS | BATU32_VP))) {
        return PPC_BAT_FLUSH_NOTHING;
    }

    *base = batu & ~0x0001FFFF;
    *end = *base + mask + 0x00020000;
    /* Flushing more than 1024 4K pages is slower than a complete flush */
    if (((*end - *base) >> page_bits) > 1024) {
        return PPC_BAT_FLUSH_ALL;
    }
    return PPC_BAT_FLUSH_PAGES;
}

/*
 * Looks ea up in one BAT pair, in problem state if pr.  On a hit returns true
 * and the real address in *raddr.
 */
static inline bool ppc_bat_translate(target_ulong batu, target_ulong batl,
                                     bool pr, target_ulong ea,
                                     target_ulong *raddr)
{
    target_ulong mask;

    if (!(batu & (pr ? BATU32_VP : BATU32_VS))) {
        return false;
    }
    mask = BATU32_BEPI & ~((batu & BATU32_BL) << 15);
    if ((ea & mask) != (batu & BATU32_BEPI)) {
        return false;
    }
    *raddr = (batl & mask) | (ea & ~mask);
    return true;
}

#endif
