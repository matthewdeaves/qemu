/*
 * QTest for the PowerPC BATs, using a few instructions run under TCG in place
 * of the firmware.  qtest itself cannot see the CPU, so the guest code stores
 * what it observes in RAM.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <glib/gstdio.h>
#include "qemu/bswap.h"
#include "libqtest.h"
#include "mac99-g4.h"

#define ROM_SIZE        0x1000
#define ROM_ENTRY       0x100           /* reset vector */
#define ROM_DSI         0x300           /* data storage interrupt vector */
#define RESULT          0x2000
#define MAGIC           0xc0de0000u

/* Just enough of an assembler. */
#define LIS(d, i)       (0x3c000000u | (d) << 21 | (i))
#define LI(d, i)        (0x38000000u | (d) << 21 | (i))
#define ADDI(d, a, i)   (0x38000000u | (d) << 21 | (a) << 16 | (i))
#define ORI(a, s, i)    (0x60000000u | (s) << 21 | (a) << 16 | (i))
#define LWZ(d, i, a)    (0x80000000u | (d) << 21 | (a) << 16 | (i))
#define STW(s, i, a)    (0x90000000u | (s) << 21 | (a) << 16 | (i))
#define CMPW(a, b)      (0x7c000000u | (a) << 16 | (b) << 11)
#define BEQ(off)        (0x41820000u | (off))
#define BSELF           0x48000000u
#define SPRF(n)         (((n) & 31) << 16 | ((n) >> 5) << 11)
#define MFSPR(d, n)     (0x7c0002a6u | (d) << 21 | SPRF(n))
#define MTSPR(n, s)     (0x7c0003a6u | (s) << 21 | SPRF(n))
#define MFSR(d, n)      (0x7c0004a6u | (d) << 21 | (n) << 16)
#define MTSR(n, s)      (0x7c0001a4u | (s) << 21 | (n) << 16)
#define MFMSR(d)        (0x7c0000a6u | (d) << 21)
#define MTMSR(s)        (0x7c000124u | (s) << 21)
#define SYNC            0x7c0004acu
#define ISYNC           0x4c00012cu
#define RFI             0x4c000064u

#define SPR_SDR1        25
#define SPR_SRR0        26
#define SPR_IBAT0U      528
#define SPR_IBAT0L      529
#define SPR_DBAT0U      536
#define SPR_DBAT0L      537
#define SPR_DBAT1U      538
#define SPR_DBAT1L      539

static QTestState *start(const uint32_t *code, size_t n,
                         const uint32_t *dsi, size_t n_dsi)
{
    g_autofree uint8_t *rom = g_malloc0(ROM_SIZE);
    g_autofree char *path = NULL;
    QTestState *qts;
    size_t i;
    int fd;

    g_assert_cmpint(ROM_ENTRY + n * 4, <=, ROM_DSI);
    for (i = 0; i < n; i++) {
        stl_be_p(rom + ROM_ENTRY + i * 4, code[i]);
    }
    for (i = 0; i < n_dsi; i++) {
        stl_be_p(rom + ROM_DSI + i * 4, dsi[i]);
    }

    fd = g_file_open_tmp("qtest-bat-XXXXXX", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, rom, ROM_SIZE), ==, ROM_SIZE);
    close(fd);

    /* a G4 by name: the 970 has no BATs of this kind */
    qts = qtest_initf(MAC99_G4 " -accel tcg -bios %s", path);
    g_unlink(path);
    return qts;
}

static void wait_for(QTestState *qts, uint32_t addr, uint32_t val)
{
    gint64 end = g_get_monotonic_time() + 30 * G_TIME_SPAN_SECOND;

    while (qtest_readl(qts, addr) != val) {
        g_assert_cmpint(g_get_monotonic_time(), <, end);
        g_usleep(1000);
    }
}

static void test_reset(void)
{
    static const uint32_t code[] = {
        LI(4, RESULT),
        LWZ(5, 0, 4),
        LIS(6, MAGIC >> 16),
        CMPW(5, 6),
        BEQ(12 * 4),                    /* second boot: only read them */

        LIS(3, 0xc000), ORI(3, 3, 0x1fff),
        LI(7, 2),
        MTSPR(SPR_IBAT0L, 7), MTSPR(SPR_IBAT0U, 3),
        MTSPR(SPR_DBAT0L, 7), MTSPR(SPR_DBAT0U, 3),
        LIS(3, 0x2000), ORI(3, 3, 0x1234),
        MTSR(1, 3),
        STW(6, 0, 4),

        MFSPR(7, SPR_IBAT0U), STW(7, 4, 4),
        MFSPR(7, SPR_IBAT0L), STW(7, 8, 4),
        MFSPR(7, SPR_DBAT0U), STW(7, 12, 4),
        MFSPR(7, SPR_DBAT0L), STW(7, 16, 4),
        MFSR(7, 1), STW(7, 20, 4),
        LWZ(8, 24, 4), ADDI(8, 8, 1),
        SYNC,
        STW(8, 24, 4),                  /* boot count, last */
        BSELF,
    };
    static const uint32_t set[5] = {
        0xc0001fff, 2, 0xc0001fff, 2, 0x20001234,
    };
    QTestState *qts = start(code, ARRAY_SIZE(code), NULL, 0);
    int i;

    wait_for(qts, RESULT + 24, 1);
    for (i = 0; i < 5; i++) {
        g_assert_cmphex(qtest_readl(qts, RESULT + 4 + i * 4), ==, set[i]);
    }

    qtest_system_reset(qts);

    wait_for(qts, RESULT + 24, 2);
    for (i = 0; i < 5; i++) {
        g_assert_cmphex(qtest_readl(qts, RESULT + 4 + i * 4), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * Invalidating a 4 MiB BAT must drop the translations of the whole block, not
 * only of the first 128 KiB.
 */
static void test_invalidate_large(void)
{
    static const uint32_t code[] = {
        LI(4, RESULT),
        LIS(8, 0x0070),                 /* physical 7 MiB */
        LI(7, 0x1111),
        STW(7, 0, 8),
        LIS(3, 0x0010),
        MTSPR(SPR_SDR1, 3),             /* an empty hash table */
        LI(3, 2), MTSPR(SPR_DBAT0L, 3),
        LI(3, 3), MTSPR(SPR_DBAT0U, 3), /* identity, 128 KiB */
        LIS(3, 0x0040), ORI(3, 3, 2), MTSPR(SPR_DBAT1L, 3),
        LIS(3, 0x4000), ORI(3, 3, 0x7f), MTSPR(SPR_DBAT1U, 3),
        MFMSR(11), ORI(11, 11, 0x10), MTMSR(11), ISYNC,

        LIS(8, 0x4030),                 /* 3 MiB into the block */
        LWZ(7, 0, 8),
        STW(7, 4, 4),

        LI(7, 0), MTSPR(SPR_DBAT1U, 7), ISYNC,
        LI(10, 0),
        LWZ(7, 0, 8),                   /* must now fault */
        STW(7, 8, 4),
        STW(10, 12, 4),
        LIS(6, MAGIC >> 16),
        SYNC,
        STW(6, 0, 4),
        BSELF,
    };
    static const uint32_t dsi[] = {     /* note it and skip the access */
        MFSPR(9, SPR_SRR0), ADDI(9, 9, 4), MTSPR(SPR_SRR0, 9),
        LI(10, 1),
        RFI,
    };
    QTestState *qts = start(code, ARRAY_SIZE(code), dsi, ARRAY_SIZE(dsi));

    wait_for(qts, RESULT, MAGIC);
    g_assert_cmphex(qtest_readl(qts, RESULT + 4), ==, 0x1111);
    g_assert_cmphex(qtest_readl(qts, RESULT + 12), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RESULT + 8), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-bat/reset", test_reset);
    qtest_add_func("ppc-bat/invalidate-large", test_invalidate_large);
    return g_test_run();
}
