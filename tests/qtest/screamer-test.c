/*
 * QTest for the Screamer sound device in the mac99 mac-io device.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "mac99-macio.h"

#define SCREAMER_BASE   (MACIO_BASE + 0x14000)
#define CODEC_CTRL      (SCREAMER_BASE + 0x10)
#define CODEC_STAT      (SCREAMER_BASE + 0x20)

#define STAT_VALID      (1u << 22)
/* Crystal manufacturer, AWACS revision, data valid. */
#define STAT_IDLE       (STAT_VALID | 0x3000 | 0x100)

static void codec_write(QTestState *qts, int reg, uint32_t val)
{
    le_writel(qts, CODEC_CTRL, reg << 12 | val);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-M mac99 -audio none");

    map_macio(qts);
    return qts;
}

static void test_readback(void)
{
    /* Register 3 does not exist, 7 selects what is read back. */
    static const uint32_t regs[7] = {
        0x111, 0x012, 0x123, 0x3ff, 0x240, 0x350, 0x861,
    };
    QTestState *qts = start();
    int i;

    for (i = 0; i < 7; i++) {
        codec_write(qts, i, regs[i]);
    }

    for (i = 0; i < 7; i++) {
        codec_write(qts, 7, 1 | i << 1);
        g_assert_cmphex(le_readl(qts, CODEC_STAT), ==,
                        STAT_VALID | (i == 3 ? 0 : regs[i] << 4));
    }

    /* Bits above the three-bit select must not widen it. */
    codec_write(qts, 7, 0x1f);
    g_assert_cmphex(le_readl(qts, CODEC_STAT), ==, STAT_VALID | 0x1f << 4);

    codec_write(qts, 7, 0);
    g_assert_cmphex(le_readl(qts, CODEC_STAT), ==, STAT_IDLE);
    qtest_quit(qts);
}

static void test_status_read_only(void)
{
    QTestState *qts = start();

    g_assert_cmphex(le_readl(qts, CODEC_STAT), ==, STAT_IDLE);
    le_writel(qts, CODEC_STAT, 0xffffffff);
    g_assert_cmphex(le_readl(qts, CODEC_STAT), ==, STAT_IDLE);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("screamer/codec-readback", test_readback);
    qtest_add_func("screamer/status-read-only", test_status_read_only);
    return g_test_run();
}
