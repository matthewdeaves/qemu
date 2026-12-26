/*
 * QTest helpers for the mac-io device of the mac99 machine.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef QTEST_MAC99_MACIO_H
#define QTEST_MAC99_MACIO_H

#include "qemu/bswap.h"
#include "libqtest.h"
#include "mac99-g4.h"

/* Config space of the Uni-North PCI bus that mac-io sits on. */
#define UNIN_CFG_ADDR   0xf2800000u
#define UNIN_CFG_DATA   0xf2c00000u

#define APPLE_VENDOR    0x106b
#define KEYLARGO_MACIO  0x0022

#define MACIO_BASE      0x80000000u

/* mac-io registers are little-endian; qtest accesses are in target order. */
static inline void le_writel(QTestState *qts, uint32_t addr, uint32_t val)
{
    qtest_writel(qts, addr, bswap32(val));
}

static inline uint32_t le_readl(QTestState *qts, uint32_t addr)
{
    return bswap32(qtest_readl(qts, addr));
}

static inline void cfg_select(QTestState *qts, int devfn, int reg)
{
    le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | devfn << 8 | reg);
}

static inline void map_macio(QTestState *qts)
{
    int devfn;

    for (devfn = 0; devfn < 256; devfn += 8) {
        cfg_select(qts, devfn, 0);
        if (le_readl(qts, UNIN_CFG_DATA) ==
            (KEYLARGO_MACIO << 16 | APPLE_VENDOR)) {
            cfg_select(qts, devfn, 0x10);       /* BAR 0 */
            le_writel(qts, UNIN_CFG_DATA, MACIO_BASE);
            cfg_select(qts, devfn, 0x04);       /* memory space enable */
            le_writel(qts, UNIN_CFG_DATA, 0x2);
            return;
        }
    }
    g_assert_not_reached();
}

#endif
