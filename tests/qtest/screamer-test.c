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

/* The TX channel of the sound device in mac-io's DMA controller. */
#define DBDMA_TX        (MACIO_BASE + 0x8000 + 0x10 * 0x80)
#define DBDMA_CTRL      (DBDMA_TX + 0x00)
#define DBDMA_CMDPTR    (DBDMA_TX + 0x0c)
#define DBDMA_RUN       0x8000
#define DBDMA_OUTPUT_LAST  0x1000
#define DBDMA_STOP_CMD     0x7000

#define TX_CMDS         0x100000u
#define TX_DATA         0x101000u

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

/* One DBDMA command, little-endian in memory. */
static void tx_cmd(QTestState *qts, uint32_t at, uint16_t command,
                   uint16_t count, uint32_t addr)
{
    qtest_writew(qts, at + 0, bswap16(count));
    qtest_writew(qts, at + 2, bswap16(command));
    le_writel(qts, at + 4, addr);
    le_writel(qts, at + 8, 0);
    le_writel(qts, at + 12, 0);
}

static void tx_start(QTestState *qts, uint16_t bytes)
{
    tx_cmd(qts, TX_CMDS, DBDMA_OUTPUT_LAST, bytes, TX_DATA);
    tx_cmd(qts, TX_CMDS + 16, DBDMA_STOP_CMD, 0, 0);
    le_writel(qts, DBDMA_CMDPTR, TX_CMDS);
    le_writel(qts, DBDMA_CTRL, DBDMA_RUN << 16 | DBDMA_RUN);
}

/* The status word the controller writes back when a command is done. */
static uint16_t tx_status(QTestState *qts)
{
    return bswap16(qtest_readw(qts, TX_CMDS + 14));
}

/*
 * A transfer that is not a whole number of frames must still complete.
 * Without a voice to play to, the device used to stay in its pacing
 * callback for ever and QEMU stopped answering.
 */
static void check_odd_length(const char *audio)
{
    g_autofree char *args = g_strdup_printf("-M mac99 %s", audio);
    QTestState *qts = qtest_init(args);
    const uint16_t lengths[] = { 6, 2 };

    map_macio(qts);
    for (unsigned i = 0; i < ARRAY_SIZE(lengths); i++) {
        tx_start(qts, lengths[i]);
        qtest_clock_step(qts, 10 * 1000 * 1000);
        g_assert_cmphex(tx_status(qts), !=, 0);
        le_writel(qts, DBDMA_CTRL, DBDMA_RUN << 16);
    }
    qtest_quit(qts);
}

static void test_odd_length(void)
{
    check_odd_length("-audio none");
}

static void test_odd_length_no_voice(void)
{
    check_odd_length("-audio driver=none,out.voices=0");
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
    qtest_add_func("screamer/odd-length", test_odd_length);
    qtest_add_func("screamer/odd-length-no-voice", test_odd_length_no_voice);
    return g_test_run();
}
