/*
 * QTest for the KeyLargo OpenPIC inside the mac99 mac-io device.
 *
 * Only the Freescale models create the MPIC timers, but every model maps the
 * timer registers, so writing them must not touch a timer that does not exist.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "mac99-macio.h"

#define OPENPIC_BASE    (MACIO_BASE + 0x40000)
#define TBCR(n)         (OPENPIC_BASE + 0x1110 + (n) * 0x40)
#define TBCR_CI         0x80000000u

static void test_timer_registers(void)
{
    QTestState *qts = qtest_init("-M mac99");
    int i;

    map_macio(qts);

    for (i = 0; i < 4; i++) {
        /* Reset value: counting inhibited. */
        g_assert_cmphex(le_readl(qts, TBCR(i)), ==, TBCR_CI);

        /* Lift the inhibit with a zero count (the timer_del() path) ... */
        le_writel(qts, TBCR(i), 0);
        g_assert_cmphex(le_readl(qts, TBCR(i)), ==, 0);
        le_writel(qts, TBCR(i), TBCR_CI);

        /* ... and with a real count (the timer_mod() path). */
        le_writel(qts, TBCR(i), 1000);
        g_assert_cmphex(le_readl(qts, TBCR(i)), ==, 1000);
    }

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("openpic-macio/timer-registers", test_timer_registers);
    return g_test_run();
}
