/*
 * QTest for the Screamer sound device in the mac99 mac-io device.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include "libqtest.h"
#include "mac99-macio.h"
#include "mac-state-qtest.h"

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
    QTestState *qts = qtest_init(MAC99_G4 " -audio none");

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
    g_autofree char *args = g_strdup_printf(MAC99_G4 " %s", audio);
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

/* Where the object of the given type sits in the QOM tree, or NULL. */
static char *find_object(QTestState *qts, const char *path, const char *type)
{
    g_autofree char *want = g_strdup_printf("child<%s>", type);
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-list',"
                                "  'arguments': { 'path': %s } }", path);
    QList *list = qdict_get_qlist(rsp, "return");
    char *found = NULL;
    QListEntry *e;

    QLIST_FOREACH_ENTRY(list, e) {
        QDict *prop = qobject_to(QDict, qlist_entry_obj(e));
        const char *kind = qdict_get_str(prop, "type");

        if (!found && g_str_has_prefix(kind, "child<")) {
            g_autofree char *child = g_strdup_printf(
                "%s/%s", path, qdict_get_str(prop, "name"));

            found = !strcmp(kind, want) ? g_strdup(child)
                                        : find_object(qts, child, type);
        }
    }
    qobject_unref(rsp);
    return found;
}

static char *qom_link(QTestState *qts, const char *path, const char *prop)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get',"
                                "  'arguments': { 'path': %s,"
                                "                 'property': %s } }",
                           path, prop);
    char *val = g_strdup(qdict_get_str(rsp, "return"));

    qobject_unref(rsp);
    return val;
}

/*
 * The Old World machine gives the device three interrupt lines: the chip's,
 * the playing channel's and the recording channel's.
 */
static void test_oldworld_irqs(void)
{
    static const char *const input[3] = { "[17]", "[8]", "[9]" };
    QTestState *qts = qtest_init("-M g3beige");
    g_autofree char *path = find_object(qts, "/machine", "screamer");

    g_assert_nonnull(path);
    for (int i = 0; i < 3; i++) {
        g_autofree char *prop = g_strdup_printf("sysbus-irq[%d]", i);
        g_autofree char *link = qom_link(qts, path, prop);

        g_assert_true(g_str_has_suffix(link, input[i]));
    }
    qtest_quit(qts);
}

/* A command line with no audio backend still starts a Mac: it is silent. */
static void test_no_backend(void)
{
    const char *argv[] = {
        "/bin/sh", "-c",
        "echo quit | exec \"$0\" " MAC99_G4 " -nodefaults -display none -S "
        "-monitor stdio", getenv("QTEST_QEMU_BINARY"), NULL
    };
    g_autoptr(GError) err = NULL;
    g_autofree char *out = NULL;
    g_autofree char *err_out = NULL;
    int status = 0;

    g_assert_true(g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_DEFAULT,
                               NULL, NULL, &out, &err_out, &status, &err));
    g_assert_no_error(err);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 0);
}

#define MSEC (1000 * 1000)

/* The words of the descriptor are only written back when it completes. */
static void test_stopped_channel(void)
{
    QTestState *qts = start();

    tx_start(qts, 0x4000);              /* 93 ms of sound */
    qtest_clock_step(qts, 10 * MSEC);
    g_assert_cmphex(tx_status(qts), ==, 0);
    le_writel(qts, DBDMA_CTRL, DBDMA_RUN << 16);
    qtest_clock_step(qts, 500 * MSEC);
    g_assert_cmphex(tx_status(qts), ==, 0);
    g_assert_cmphex(le_readl(qts, DBDMA_CMDPTR), ==, TX_CMDS);
    qtest_quit(qts);
}

/* A transfer and the codec's registers go with the machine. */
static void test_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = start();

    codec_write(qts, 4, 0x123);
    tx_start(qts, 0x4000);
    qtest_clock_step(qts, 10 * MSEC);
    g_assert_cmphex(tx_status(qts), ==, 0);
    save_machine(qts, path);
    qtest_quit(qts);

    qts = load_machine(MAC99_G4 " -audio none", path);
    g_assert_nonnull(qts);
    map_macio(qts);
    codec_write(qts, 7, 1 | 4 << 1);
    g_assert_cmphex(le_readl(qts, CODEC_STAT), ==, STAT_VALID | 0x123 << 4);
    qtest_clock_step(qts, 500 * MSEC);
    g_assert_cmphex(tx_status(qts), !=, 0);
    qtest_quit(qts);
    unlink(path);
}

/* Reset lets go of a transfer: nothing completes it afterwards. */
static void test_reset(void)
{
    QTestState *qts = start();

    tx_start(qts, 0x4000);
    qtest_clock_step(qts, 10 * MSEC);
    qtest_system_reset(qts);
    map_macio(qts);
    qtest_clock_step(qts, 500 * MSEC);
    g_assert_cmphex(tx_status(qts), ==, 0);
    qtest_quit(qts);
}

/* Play a loud 93 ms and say whether any of it reached the host. */
static bool audible(uint32_t codec1)
{
    g_autofree char *path = temp_file();
    g_autofree char *args = g_strdup_printf(
        MAC99_G4 " -audiodev driver=wav,id=snd,path=%s "
        "-global screamer.audiodev=snd", path);
    g_autofree char *data = NULL;
    QTestState *qts = qtest_init(args);
    bool heard = false;
    gsize len;

    map_macio(qts);
    qtest_memset(qts, TX_DATA, 0x40, 0x4000);
    codec_write(qts, 1, codec1);
    tx_start(qts, 0x4000);
    qtest_clock_step(qts, 500 * MSEC);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(path, &data, &len, NULL));
    g_assert_cmpuint(len, >, 44);
    for (gsize i = 44; i < len; i++) {
        heard |= data[i] != 0;
    }
    unlink(path);
    return heard;
}

static void test_mute(void)
{
    g_assert_true(audible(0));
    g_assert_false(audible(0x80));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("screamer/codec-readback", test_readback);
    qtest_add_func("screamer/status-read-only", test_status_read_only);
    qtest_add_func("screamer/odd-length", test_odd_length);
    qtest_add_func("screamer/odd-length-no-voice", test_odd_length_no_voice);
    qtest_add_func("screamer/oldworld-irqs", test_oldworld_irqs);
    qtest_add_func("screamer/no-backend", test_no_backend);
    qtest_add_func("screamer/stopped-channel", test_stopped_channel);
    qtest_add_func("screamer/migrate", test_migrate);
    qtest_add_func("screamer/reset", test_reset);
    qtest_add_func("screamer/mute", test_mute);
    return g_test_run();
}
