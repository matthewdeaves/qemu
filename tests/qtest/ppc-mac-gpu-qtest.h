/*
 * What the ppc-mac-gpu qtests share: find the card on the mac99 PCI bus,
 * map its video memory and registers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef PPC_MAC_GPU_QTEST_H
#define PPC_MAC_GPU_QTEST_H

#include "qemu/bswap.h"
#include "qemu/units.h"
#include "libqtest.h"
#include "mac99-g4.h"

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
    QTestState *qts = qtest_init(MAC99_G4 " -vga none "
                                 "-device ppc-mac-gpu,vgamem_mb=8");

    map_card(qts);
    return qts;
}

/* Type-0 packet writing one register. */
#define PACKET0(reg)        ((uint32_t)(reg) >> 2)

#define BIOS_0_SCRATCH      0x0010
#define AIC_CTRL            0x01d0
#define AIC_PT_BASE         0x01d8
#define AIC_LO_ADDR         0x01dc
#define AIC_HI_ADDR         0x01e0
#define CP_RB_BASE          0x0700
#define CP_RB_CNTL          0x0704
#define CP_RB_RPTR          0x0710
#define CP_RB_WPTR          0x0714

/* A page of RAM for the ring, seen by the card through a GART of one page. */
#define GART_TABLE          0x100000u
#define RING_PHYS           0x200000u
#define RING_GPU            0x10000000u

static inline void ring_setup(QTestState *qts)
{
    /* the table's entries are little-endian */
    qtest_writel(qts, GART_TABLE, bswap32(RING_PHYS | 1));
    reg_write(qts, AIC_PT_BASE, GART_TABLE);
    reg_write(qts, AIC_LO_ADDR, RING_GPU);
    reg_write(qts, AIC_HI_ADDR, RING_GPU + 0xfff);
    reg_write(qts, AIC_CTRL, 1);
    reg_write(qts, CP_RB_BASE, RING_GPU);
    reg_write(qts, CP_RB_CNTL, 8);      /* 512 dwords */
}

/*
 * A NOP packet of 602 dwords on the ring of 512: the first 511 are taken off
 * the ring and held in the card, and 91 are still to come.
 */
#define LONG_PACKET_REST    91

static inline void stage_long_packet(QTestState *qts)
{
    qtest_memset(qts, RING_PHYS, 0, 4096);
    qtest_writel(qts, RING_PHYS, 0xc0001000u | 600u << 16);
    reg_write(qts, CP_RB_WPTR, 511);
    g_assert_cmpuint(reg_read(qts, CP_RB_RPTR), ==, 511);
}

#endif
