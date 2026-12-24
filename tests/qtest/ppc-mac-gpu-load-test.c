/*
 * QTest: what the ppc-mac-gpu takes from outside the guest.  A snapshot
 * comes from a file and its counts index arrays; a property comes from the
 * command line and sizes a PCI region.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qobject/qdict.h"
#include "ppc-mac-gpu-qtest.h"

#define HWC_BASE            0xff00
#define HWC_SIZE_REG        (HWC_BASE + 0x00)

#define CARD_ARGS "-M mac99 -vga none -device ppc-mac-gpu,vgamem_mb=8 "

/* Save the machine with a 37 x 41 cursor and hand back the stream. */
static void save_state(const char *path, uint8_t **data, gsize *len)
{
    QTestState *qts = start();
    g_autofree char *uri = g_strdup_printf("file:%s", path);
    g_autoptr(GError) err = NULL;

    reg_write(qts, HWC_SIZE_REG, 41 << 16 | 37);
    qtest_qmp_assert_success(qts, "{ 'execute': 'migrate',"
                             "  'arguments': { 'uri': %s } }", uri);
    for (;;) {
        QDict *rsp = qtest_qmp_assert_success_ref(
            qts, "{ 'execute': 'query-migrate' }");
        const char *status = qdict_get_try_str(rsp, "status");
        bool done = status && !strcmp(status, "completed");

        g_assert(!status || strcmp(status, "failed"));
        qobject_unref(rsp);
        if (done) {
            break;
        }
        g_usleep(10000);
    }
    qtest_quit(qts);
    g_file_get_contents(path, (char **)data, len, &err);
    g_assert_no_error(err);
}

/* Offer the stream to a new machine; true if it was accepted. */
static bool load_state(const char *path, const uint8_t *data, gsize len)
{
    g_autofree char *uri = g_strdup_printf("file:%s", path);
    QTestState *qts;
    bool accepted;

    g_assert(g_file_set_contents(path, (const char *)data, len, NULL));
    qts = qtest_init(CARD_ARGS "-incoming defer");
    qtest_qmp_assert_success(qts, "{ 'execute': 'migrate-incoming',"
                             "  'arguments': { 'uri': %s,"
                             "                 'exit-on-error': false } }",
                             uri);
    for (;;) {
        QDict *rsp = qtest_qmp_assert_success_ref(
            qts, "{ 'execute': 'query-migrate' }");
        const char *status = qdict_get_try_str(rsp, "status");
        bool done = status && (!strcmp(status, "completed") ||
                               !strcmp(status, "failed"));

        accepted = done && !strcmp(status, "completed");
        qobject_unref(rsp);
        if (done) {
            break;
        }
        g_usleep(10000);
    }
    qtest_quit(qts);
    return accepted;
}

static uint8_t *find(uint8_t *data, gsize len, const void *what, size_t n)
{
    for (gsize i = 0; i + n <= len; i++) {
        if (!memcmp(data + i, what, n)) {
            return data + i;
        }
    }
    return NULL;
}

static void check_snapshot(void (*damage)(uint8_t *data, gsize len))
{
    g_autofree char *path = NULL;
    g_autofree uint8_t *data = NULL;
    gsize len;
    int fd = g_file_open_tmp("gpu-state-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    save_state(path, &data, &len);
    g_assert_true(load_state(path, data, len));
    damage(data, len);
    g_assert_false(load_state(path, data, len));
    unlink(path);
}

/* A cursor larger than the 64 x 64 picture there is room for. */
static void damage_cursor(uint8_t *data, gsize len)
{
    uint8_t size[8];
    uint8_t *at;

    stl_be_p(size, 37);
    stl_be_p(size + 4, 41);
    at = find(data, len, size, sizeof(size));
    g_assert_nonnull(at);
    stl_be_p(at, 4096);
    stl_be_p(at + 4, 4096);
}

/*
 * Every register all ones, so every count and index held among them points
 * far outside its array.  The size of the register block is in the stream's
 * own description of itself.
 */
static void damage_registers(uint8_t *data, gsize len)
{
    static const char field[] = "\"name\": \"regs\", \"type\": \"buffer\", \"size\": ";
    uint8_t *desc = find(data, len, field, strlen(field));
    uint8_t size_be[4];
    uint8_t cursor[8];
    uint32_t size;
    uint8_t *at;

    g_assert_nonnull(desc);
    size = g_ascii_strtoull((char *)desc + strlen(field), NULL, 10);
    g_assert_cmpuint(size, >, 4096);
    stl_be_p(size_be, size);
    /* regs_size precedes the block, which precedes the cursor's numbers. */
    stl_be_p(cursor, 37);
    stl_be_p(cursor + 4, 41);
    at = find(data, len, cursor, sizeof(cursor));
    g_assert_nonnull(at);
    for (at -= size + 4; at > data; at--) {
        if (!memcmp(at, size_be, sizeof(size_be))) {
            break;
        }
    }
    g_assert_true(at > data);
    memset(at + 4, 0xff, size);
}

static void test_snapshot_cursor(void)
{
    check_snapshot(damage_cursor);
}

static void test_snapshot_registers(void)
{
    check_snapshot(damage_registers);
}

/* Only a power of two can be a PCI region; say so rather than abort. */
static void test_vram_size(void)
{
    g_autofree char *cmd = g_strdup_printf(
        "%s -M mac99 -vga none -nodefaults -audio none -display none "
        "-device ppc-mac-gpu,vgamem_mb=100", getenv("QTEST_QEMU_BINARY"));
    g_autofree char *err_out = NULL;
    g_autoptr(GError) err = NULL;
    int status = 0;

    g_assert_true(g_spawn_command_line_sync(cmd, NULL, &err_out, &status,
                                            &err));
    g_assert_no_error(err);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 1);
    g_assert_nonnull(strstr(err_out, "vgamem_mb"));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/load/snapshot-cursor", test_snapshot_cursor);
    qtest_add_func("ppc-mac-gpu/load/snapshot-registers",
                   test_snapshot_registers);
    qtest_add_func("ppc-mac-gpu/load/vram-size", test_vram_size);
    return g_test_run();
}
