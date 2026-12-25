/*
 * QTest: what a guest can put in the command processor's way.  A command
 * buffer may start another one, and a packet may write any register, the
 * ones that start the processor among them.  Each case here used to recurse
 * until QEMU died or never came back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "ppc-mac-gpu-qtest.h"

#define MM_INDEX            0x0000
#define MM_DATA             0x0004
#define BIOS_0_SCRATCH      0x0010
#define BIOS_1_SCRATCH      0x0014
#define AIC_CTRL            0x01d0
#define AIC_PT_BASE         0x01d8
#define AIC_LO_ADDR         0x01dc
#define AIC_HI_ADDR         0x01e0
#define CP_RB_BASE          0x0700
#define CP_RB_CNTL          0x0704
#define CP_RB_WPTR          0x0714
#define CP_IB_BASE          0x0738
#define CP_IB_BUFSZ         0x073c

/* Type-0 packet writing one register. */
#define PACKET0(reg)        ((uint32_t)(reg) >> 2)

/* Where the tests keep buffers: offsets into video memory, and RAM. */
#define IB_A                0x1000u
#define IB_B                0x4000u
#define GART_TABLE          0x100000u
#define RING_PHYS           0x200000u
#define RING_GPU            0x10000000u

/* The card reads command dwords big-endian, qtest's own order here. */
static void vram_dwords(QTestState *qts, uint32_t offset,
                        const uint32_t *dw, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        qtest_writel(qts, VRAM_BASE + offset + i * 4, dw[i]);
    }
}

static void kick_ib(QTestState *qts, uint32_t offset, uint32_t dwords)
{
    reg_write(qts, CP_IB_BASE, offset);
    reg_write(qts, CP_IB_BUFSZ, dwords);
}

static void submit(QTestState *qts, uint32_t offset, const uint32_t *dw,
                   unsigned n)
{
    vram_dwords(qts, offset, dw, n);
    kick_ib(qts, offset, n);
}

static void assert_alive(QTestState *qts)
{
    reg_write(qts, BIOS_1_SCRATCH, 0x600dcafe);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x600dcafe);
}

/* Two levels, as the hardware has, still run. */
static void test_ib_nested(void)
{
    QTestState *qts = start();
    const uint32_t outer[] = {
        PACKET0(CP_IB_BASE), IB_B, PACKET0(CP_IB_BUFSZ), 2,
    };
    const uint32_t inner[] = { PACKET0(BIOS_0_SCRATCH), 0x12345678 };

    vram_dwords(qts, IB_A, outer, ARRAY_SIZE(outer));
    vram_dwords(qts, IB_B, inner, ARRAY_SIZE(inner));
    kick_ib(qts, IB_A, ARRAY_SIZE(outer));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x12345678);
    qtest_quit(qts);
}

static void test_ib_starts_itself(void)
{
    QTestState *qts = start();
    const uint32_t ib[] = { PACKET0(CP_IB_BUFSZ), 2 };

    vram_dwords(qts, IB_A, ib, ARRAY_SIZE(ib));
    kick_ib(qts, IB_A, ARRAY_SIZE(ib));
    assert_alive(qts);
    qtest_quit(qts);
}

/*
 * A depth limit alone is not enough: a buffer that starts itself many
 * times over is that number to the power of the depth.
 */
static void test_ib_fans_out(void)
{
    QTestState *qts = start();

    for (unsigned i = 0; i < 512; i++) {
        const uint32_t pkt[] = { PACKET0(CP_IB_BUFSZ), 1024 };

        vram_dwords(qts, IB_A + i * 8, pkt, ARRAY_SIZE(pkt));
    }
    kick_ib(qts, IB_A, 1024);
    assert_alive(qts);

    /* The next submission starts with a full allowance again. */
    const uint32_t after[] = { PACKET0(BIOS_0_SCRATCH), 0xfeedface };
    vram_dwords(qts, IB_B, after, ARRAY_SIZE(after));
    kick_ib(qts, IB_B, ARRAY_SIZE(after));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0xfeedface);
    qtest_quit(qts);
}

/* A packet in the ring moves the ring's own write pointer. */
static void test_ring_kicks_itself(void)
{
    QTestState *qts = start();
    const uint32_t ring[] = {
        PACKET0(CP_RB_WPTR), 4, PACKET0(BIOS_0_SCRATCH), 0x0badf00d,
    };

    /* one page of card address space, the table's entries little-endian */
    qtest_writel(qts, GART_TABLE, bswap32(RING_PHYS | 1));
    for (unsigned i = 0; i < ARRAY_SIZE(ring); i++) {
        qtest_writel(qts, RING_PHYS + i * 4, ring[i]);
    }
    reg_write(qts, AIC_PT_BASE, GART_TABLE);
    reg_write(qts, AIC_LO_ADDR, RING_GPU);
    reg_write(qts, AIC_HI_ADDR, RING_GPU + 0xfff);
    reg_write(qts, AIC_CTRL, 1);
    reg_write(qts, CP_RB_BASE, RING_GPU);
    reg_write(qts, CP_RB_CNTL, 8);
    reg_write(qts, CP_RB_WPTR, 2);
    assert_alive(qts);
    qtest_quit(qts);
}

/* MM_INDEX aimed at MM_DATA: the indirect access must not chase itself. */
static void test_mm_index_on_itself(void)
{
    QTestState *qts = start();

    reg_write(qts, MM_INDEX, MM_DATA);
    reg_write(qts, MM_DATA, 1);
    reg_read(qts, MM_DATA);
    assert_alive(qts);
    qtest_quit(qts);
}

/* Data read as a header writes nothing, and nothing after it runs. */
static void test_ib_runaway(void)
{
    QTestState *qts = start();
    uint32_t ib[64] = { PACKET0(BIOS_0_SCRATCH), 0x600d, 0x3f800000 };

    for (unsigned i = 3; i + 1 < ARRAY_SIZE(ib); i += 2) {
        ib[i] = PACKET0(BIOS_1_SCRATCH);
        ib[i + 1] = 0x0bad;
    }
    ib[ARRAY_SIZE(ib) - 1] = 0x80000000;
    reg_write(qts, BIOS_1_SCRATCH, 0x1234);
    submit(qts, IB_A, ib, ARRAY_SIZE(ib));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x600d);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x1234);
    assert_alive(qts);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/cp/ib-nested", test_ib_nested);
    qtest_add_func("ppc-mac-gpu/cp/ib-starts-itself", test_ib_starts_itself);
    qtest_add_func("ppc-mac-gpu/cp/ib-fans-out", test_ib_fans_out);
    qtest_add_func("ppc-mac-gpu/cp/ring-kicks-itself", test_ring_kicks_itself);
    qtest_add_func("ppc-mac-gpu/cp/mm-index-on-itself",
                   test_mm_index_on_itself);
    qtest_add_func("ppc-mac-gpu/cp/ib-runaway", test_ib_runaway);
    return g_test_run();
}
