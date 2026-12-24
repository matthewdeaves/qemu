/*
 * QTest: what a machine reset clears and a migration carries, for the 3D
 * state of the ati-radeon-9700 and the AGP GART base of the host bridge.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qobject/qdict.h"
#include "qemu/bswap.h"
#include "mac-state-qtest.h"
#include "ppc-mac-gpu-qtest.h"

#define CARD_ARGS "-M mac99 -vga none -device ati-radeon-9700,vgamem_mb=8"

#define PVS_INDEX       0x2200
#define PVS_DATA        0x2208
#define SHADOWED        0x0AB4
#define PATTERN         0x5ca1ab00u

/* The AGP bridge's own config space, device 11. */
#define AGP_CFG_ADDR    0xf0800000u
#define AGP_CFG_DATA    0xf0c00000u
#define AGP_GART_BASE   (0x80000000u | 11 << 11 | 0x8c)

static QTestState *start_card(void)
{
    QTestState *qts = qtest_init(CARD_ARGS);

    map_card(qts);
    return qts;
}

/* Is the vertex program memory written by write_pvs() in the stream? */
static bool stream_has_pvs(const char *path)
{
    g_autofree char *data = NULL;
    uint8_t want[32];
    gsize len;

    g_assert_true(g_file_get_contents(path, &data, &len, NULL));
    for (int i = 0; i < 8; i++) {
        stl_be_p(want + 4 * i, PATTERN + i);
    }
    for (gsize i = 0; i + sizeof(want) <= len; i++) {
        if (!memcmp(data + i, want, sizeof(want))) {
            return true;
        }
    }
    return false;
}

static void write_pvs(QTestState *qts)
{
    reg_write(qts, PVS_INDEX, 0);
    for (int i = 0; i < 8; i++) {
        reg_write(qts, PVS_DATA, PATTERN + i);
    }
}

static void test_card_migrate(void)
{
    g_autofree char *first = temp_file();
    g_autofree char *second = temp_file();
    QTestState *qts = start_card();

    write_pvs(qts);
    reg_write(qts, SHADOWED, 0x1234);
    save_machine(qts, first);
    qtest_quit(qts);
    g_assert_true(stream_has_pvs(first));

    qts = load_machine(CARD_ARGS, first);
    g_assert_nonnull(qts);
    g_assert_cmphex(reg_read(qts, SHADOWED), ==, 0x1234);
    save_machine(qts, second);
    g_assert_true(stream_has_pvs(second));
    qtest_quit(qts);
    unlink(first);
    unlink(second);
}

static void test_card_reset(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = start_card();

    write_pvs(qts);
    reg_write(qts, SHADOWED, 0x1234);
    g_assert_cmphex(reg_read(qts, SHADOWED), ==, 0x1234);
    qtest_system_reset(qts);
    map_card(qts);
    g_assert_cmphex(reg_read(qts, SHADOWED), ==, 0);
    save_machine(qts, path);
    g_assert_false(stream_has_pvs(path));
    qtest_quit(qts);
    unlink(path);
}

#define GEN_INT_CNTL    0x0040
#define GEN_INT_STATUS  0x0044

/* The vertical blank interrupt goes on in the machine that was loaded. */
static void test_vblank_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = start_card();

    reg_write(qts, GEN_INT_CNTL, 1);
    save_machine(qts, path);
    qtest_quit(qts);
    qts = load_machine(CARD_ARGS, path);
    g_assert_nonnull(qts);
    reg_write(qts, GEN_INT_STATUS, 1);              /* acknowledge */
    g_assert_cmphex(reg_read(qts, GEN_INT_STATUS) & 1, ==, 0);
    qtest_clock_step(qts, 50 * 1000 * 1000);
    g_assert_cmphex(reg_read(qts, GEN_INT_STATUS) & 1, ==, 1);
    qtest_quit(qts);
    unlink(path);
}

static uint32_t gart_base(QTestState *qts)
{
    le_writel(qts, AGP_CFG_ADDR, AGP_GART_BASE);
    return le_readl(qts, AGP_CFG_DATA);
}

static void set_gart_base(QTestState *qts, uint32_t val)
{
    le_writel(qts, AGP_CFG_ADDR, AGP_GART_BASE);
    le_writel(qts, AGP_CFG_DATA, val);
}

static void test_gart_reset(void)
{
    QTestState *qts = qtest_init("-M mac99");

    set_gart_base(qts, 0x00123000);
    g_assert_cmphex(gart_base(qts), ==, 0x00123000);
    qtest_system_reset(qts);
    g_assert_cmphex(gart_base(qts), ==, 0);
    qtest_quit(qts);
}

static void test_gart_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = qtest_init("-M mac99");

    set_gart_base(qts, 0x00123000);
    save_machine(qts, path);
    qtest_quit(qts);
    qts = load_machine("-M mac99", path);
    g_assert_nonnull(qts);
    g_assert_cmphex(gart_base(qts), ==, 0x00123000);
    qtest_quit(qts);
    unlink(path);
}

/* The "trace" property takes the live switches and no other name. */
static void test_trace(void)
{
    QTestState *qts = qtest_init("-M mac99 -vga none "
                                 "-device ppc-mac-gpu,id=gpu0");
    const char *const refused[] = { "PPCGPU_DIAG", "PPCGPU_NONSENSE", "PATH" };
    QDict *r;

    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': {"
                             " 'path': 'gpu0', 'property': 'trace',"
                             " 'value': 'PPCGPU_BLIT_LOG' } }");
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': 'gpu0', 'property': 'trace' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "PPCGPU_BLIT_LOG");
    qobject_unref(r);

    for (size_t i = 0; i < ARRAY_SIZE(refused); i++) {
        r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                      " 'path': 'gpu0', 'property': 'trace',"
                      " 'value': %s } }", refused[i]);
        g_assert(qdict_haskey(r, "error"));
        qobject_unref(r);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/state/card-migrate", test_card_migrate);
    qtest_add_func("ppc-mac-gpu/state/card-reset", test_card_reset);
    qtest_add_func("ppc-mac-gpu/state/vblank-migrate", test_vblank_migrate);
    qtest_add_func("ppc-mac-gpu/state/gart-reset", test_gart_reset);
    qtest_add_func("ppc-mac-gpu/state/gart-migrate", test_gart_migrate);
    qtest_add_func("ppc-mac-gpu/state/trace", test_trace);
    return g_test_run();
}
