/*
 * What the ppc-mac-gpu qtests share: find the card on the mac99 PCI bus,
 * map its video memory and registers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef PPC_MAC_GPU_QTEST_H
#define PPC_MAC_GPU_QTEST_H

#include "qemu/units.h"
#include "libqtest.h"

#define UNIN_CFG_ADDR   0xf2800000u
#define UNIN_CFG_DATA   0xf2c00000u

#define VRAM_BASE       0x84000000u
#define MMIO_BASE       0x88000000u
#define VRAM_SIZE       (8 * MiB)

/* PCI and these registers are little-endian; qtest is in target order. */
static inline void le_writel(QTestState *qts, uint32_t addr, uint32_t val)
{
    qtest_writel(qts, addr, bswap32(val));
}

static inline uint32_t le_readl(QTestState *qts, uint32_t addr)
{
    return bswap32(qtest_readl(qts, addr));
}

static inline void cfg_write(QTestState *qts, int devfn, int reg, uint32_t val)
{
    le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | devfn << 8 | reg);
    le_writel(qts, UNIN_CFG_DATA, val);
}

static inline void reg_write(QTestState *qts, uint32_t reg, uint32_t val)
{
    le_writel(qts, MMIO_BASE + reg, val);
}

static inline uint32_t reg_read(QTestState *qts, uint32_t reg)
{
    return le_readl(qts, MMIO_BASE + reg);
}

/* Map the card's video memory and registers; it is not mapped after reset. */
static inline void map_card(QTestState *qts)
{
    int devfn;

    for (devfn = 0; devfn < 256; devfn += 8) {
        le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | devfn << 8);
        if ((le_readl(qts, UNIN_CFG_DATA) & 0xffff) == 0x1002) {
            cfg_write(qts, devfn, 0x10, VRAM_BASE);     /* BAR 0 */
            cfg_write(qts, devfn, 0x18, MMIO_BASE);     /* BAR 2 */
            cfg_write(qts, devfn, 0x04, 0x6);
            return;
        }
    }
    g_assert_not_reached();
}

static inline QTestState *start(void)
{
    QTestState *qts = qtest_init("-M mac99 -vga none "
                                 "-device ppc-mac-gpu,vgamem_mb=8");

    map_card(qts);
    return qts;
}

#endif
