/*
 * QTest: what a machine reset clears and a migration carries, for the 2D and
 * 3D state of the ati-radeon-9700 and the AGP registers of the host bridge.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qobject/qdict.h"
#include "qemu/bswap.h"
#include "mac-state-qtest.h"
#include "ppc-mac-gpu-qtest.h"

#define CARD_ARGS MAC99_G4 " -vga none -device ati-radeon-9700,vgamem_mb=8"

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
    QTestState *qts = qtest_init(MAC99_G4);

    set_gart_base(qts, 0x00123000);
    g_assert_cmphex(gart_base(qts), ==, 0x00123000);
    qtest_system_reset(qts);
    g_assert_cmphex(gart_base(qts), ==, 0);
    qtest_quit(qts);
}

static void test_gart_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = qtest_init(MAC99_G4);

    set_gart_base(qts, 0x00123000);
    save_machine(qts, path);
    qtest_quit(qts);
    qts = load_machine(MAC99_G4, path);
    g_assert_nonnull(qts);
    g_assert_cmphex(gart_base(qts), ==, 0x00123000);
    qtest_quit(qts);
    unlink(path);
}

/*
 * BITBLT_MULTI: the form with a header copies one rectangle, the header-less
 * one that follows copies the next with the same pitches and offsets.
 */
#define CP_IB_BASE      0x0738
#define CP_IB_BUFSZ     0x073c
#define IB_AT           0x1000u
#define BLT_SRC         0x10000u
#define BLT_DST         0x20000u
#define BLT_PITCH       256             /* bytes */
#define PITCH_OFFSET(o) ((uint32_t)(BLT_PITCH >> 6) << 22 | (o) >> 10)
/* source and destination pitch/offset in the packet, 32 bpp, copy */
#define BLT_GMC         (3u | 6u << 8 | 0xccu << 16)
#define XY(x, y)        ((uint32_t)(x) << 16 | (y))
#define PACKET3(op, n)  (0xc0000000u | ((n) - 1) << 16 | (op) << 8)

static void submit_ib(QTestState *qts, const uint32_t *dw, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        qtest_writel(qts, VRAM_BASE + IB_AT + i * 4, dw[i]);
    }
    reg_write(qts, CP_IB_BASE, IB_AT);
    reg_write(qts, CP_IB_BUFSZ, n);
}

static void blit_with_header(QTestState *qts)
{
    const uint32_t ib[] = {
        PACKET3(0x9b, 6), BLT_GMC,
        PITCH_OFFSET(BLT_SRC), PITCH_OFFSET(BLT_DST),
        XY(0, 0), XY(0, 0), XY(4, 1),
    };

    for (unsigned i = 0; i < 16; i++) {
        qtest_writel(qts, VRAM_BASE + BLT_SRC + i * 4, PATTERN + i);
        qtest_writel(qts, VRAM_BASE + BLT_DST + i * 4, 0);
    }
    submit_ib(qts, ib, ARRAY_SIZE(ib));
    g_assert_cmphex(qtest_readl(qts, VRAM_BASE + BLT_DST), ==, PATTERN);
}

/* The pixel the header-less blit leaves at destination (8, 0). */
static uint32_t blit_without_header(QTestState *qts)
{
    const uint32_t ib[] = { PACKET3(0x1b, 3), XY(4, 0), XY(8, 0), XY(4, 1) };

    submit_ib(qts, ib, ARRAY_SIZE(ib));
    return qtest_readl(qts, VRAM_BASE + BLT_DST + 8 * 4);
}

#define DP_GUI_MASTER   0x146c
#define SRC_PO          0x1428
#define DST_PO          0x142c
/* the DST_HEIGHT_WIDTH door takes offsets and pitches on their own */
#define DST_OFFSET      0x1404
#define DST_PITCH       0x1408
#define SRC_OFFSET      0x15ac
#define SRC_PITCH       0x15b0
#define SRC_Y_X         0x1434
#define DST_Y_X         0x1438
#define DST_H_W         0x143c
#define DST_W_H         0x1598
#define PO_MACRO_TILE   (1u << 30)
#define GUARD           0xeeu
/* both pitch/offsets from registers, source in memory, copy */
#define GMC_COPY(dt)    (3u | (dt) << 8 | 2u << 24 | 0xccu << 16)

enum { BY_HEIGHT_WIDTH, BY_WIDTH_HEIGHT, BY_PACKET };

/* Copy w x 1 pixels from src to the start of dst, by one of three ways. */
static void copy_row(QTestState *qts, int how, unsigned dt, uint32_t src,
                     uint32_t dst, unsigned w)
{
    if (how == BY_PACKET) {
        const uint32_t ib[] = {
            PACKET3(0x9b, 6), GMC_COPY(dt), src, dst,
            XY(0, 0), XY(0, 0), XY(w, 1),
        };

        submit_ib(qts, ib, ARRAY_SIZE(ib));
        return;
    }
    reg_write(qts, DP_GUI_MASTER, GMC_COPY(dt));
    reg_write(qts, SRC_PO, src);
    reg_write(qts, DST_PO, dst);
    reg_write(qts, SRC_OFFSET, (src & 0x3fffff) << 10);
    reg_write(qts, SRC_PITCH, BLT_PITCH);
    reg_write(qts, DST_OFFSET, (dst & 0x3fffff) << 10);
    reg_write(qts, DST_PITCH, BLT_PITCH);
    reg_write(qts, SRC_Y_X, 0);
    reg_write(qts, DST_Y_X, 0);
    if (how == BY_HEIGHT_WIDTH) {
        reg_write(qts, DST_H_W, 1u << 16 | w);
    } else {
        reg_write(qts, DST_W_H, w << 16 | 1);
    }
}

/*
 * An 8 or 16 bpp copy writes the pixels of its rectangle and no byte more,
 * from memory outside the card as much as into a tiled surface.
 */
static void test_blit_narrow(void)
{
    static const struct { unsigned dt, bpp; } depth[] = { { 2, 1 }, { 4, 2 } };
    QTestState *qts = start();

    ring_setup(qts);                    /* its page of memory is the source */
    for (unsigned i = 0; i < 64; i++) {
        qtest_writeb(qts, RING_PHYS + i, i + 1);
    }
    for (int how = BY_HEIGHT_WIDTH; how <= BY_PACKET; how++) {
        for (int d = 0; d < 2; d++) {
            unsigned n = 3 * depth[d].bpp;

            for (unsigned i = 0; i < 16; i++) {
                qtest_writeb(qts, VRAM_BASE + BLT_DST + i, GUARD);
            }
            copy_row(qts, how, depth[d].dt, PITCH_OFFSET(RING_GPU),
                     PITCH_OFFSET(BLT_DST), 3);
            for (unsigned i = 0; i < 16; i++) {
                g_assert_cmphex(qtest_readb(qts, VRAM_BASE + BLT_DST + i), ==,
                                i < n ? i + 1 : GUARD);
            }
        }
    }

    /* Into a tiled surface and out again: every pixel comes back. */
    for (int d = 0; d < 2; d++) {
        uint32_t tiled = PITCH_OFFSET(0x40000) | PO_MACRO_TILE;

        for (unsigned i = 0; i < 64; i++) {
            qtest_writeb(qts, VRAM_BASE + BLT_SRC + i, i + 1);
            qtest_writeb(qts, VRAM_BASE + BLT_DST + i, 0);
        }
        copy_row(qts, BY_WIDTH_HEIGHT, depth[d].dt, PITCH_OFFSET(BLT_SRC),
                 tiled, 16);
        copy_row(qts, BY_WIDTH_HEIGHT, depth[d].dt, tiled,
                 PITCH_OFFSET(BLT_DST), 16);
        for (unsigned i = 0; i < 16 * depth[d].bpp; i++) {
            g_assert_cmphex(qtest_readb(qts, VRAM_BASE + BLT_DST + i), ==,
                            i + 1);
        }
    }
    qtest_quit(qts);
}

static void test_blit_header_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = start_card();

    blit_with_header(qts);
    save_machine(qts, path);
    qtest_quit(qts);
    qts = load_machine(CARD_ARGS, path);
    g_assert_nonnull(qts);
    g_assert_cmphex(blit_without_header(qts), ==, PATTERN + 4);
    qtest_quit(qts);
    unlink(path);
}

static void test_blit_header_reset(void)
{
    QTestState *qts = start_card();

    blit_with_header(qts);
    qtest_system_reset(qts);
    map_card(qts);
    qtest_writel(qts, VRAM_BASE + BLT_DST + 8 * 4, 0);
    g_assert_cmphex(blit_without_header(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * A packet held in the card goes with the machine: its dwords have left the
 * ring, so a snapshot without them would read the rest as headers.
 */
static void test_ring_stage_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = start_card();
    uint32_t at = LONG_PACKET_REST - 1;

    ring_setup(qts);
    stage_long_packet(qts);
    save_machine(qts, path);
    qtest_quit(qts);
    qts = load_machine(CARD_ARGS, path);
    g_assert_nonnull(qts);
    /* the rest of the packet, and a register write behind it */
    qtest_writel(qts, RING_PHYS + at * 4, PACKET0(BIOS_0_SCRATCH));
    qtest_writel(qts, RING_PHYS + (at + 1) * 4, 0xfeedface);
    reg_write(qts, CP_RB_WPTR, at + 2);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0xfeedface);
    qtest_quit(qts);
    unlink(path);
}

/*
 * The AGP command register, on the bridge that has the AGP capability when it
 * is asked for.  It sits on the other bus, again as device 11.
 */
#define AGP_CAP_ARGS    MAC99_G4 " -global uni-north-pci.agp-capable=on"
#define AGP_COMMAND     (11 << 11 | 0x88)

static uint32_t agp_command(QTestState *qts)
{
    le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | AGP_COMMAND);
    return le_readl(qts, UNIN_CFG_DATA);
}

static void set_agp_command(QTestState *qts, uint32_t val)
{
    le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | AGP_COMMAND);
    le_writel(qts, UNIN_CFG_DATA, val);
}

static void test_agp_command_reset(void)
{
    QTestState *qts = qtest_init(AGP_CAP_ARGS);

    set_agp_command(qts, 0x1f000301);
    g_assert_cmphex(agp_command(qts), ==, 0x1f000301);
    qtest_system_reset(qts);
    g_assert_cmphex(agp_command(qts), ==, 0);
    qtest_quit(qts);
}

/* With no GART programmed, the command alone is worth carrying. */
static void test_agp_command_migrate(void)
{
    g_autofree char *path = temp_file();
    QTestState *qts = qtest_init(AGP_CAP_ARGS);

    set_agp_command(qts, 0x1f000301);
    save_machine(qts, path);
    qtest_quit(qts);
    qts = load_machine(AGP_CAP_ARGS, path);
    g_assert_nonnull(qts);
    g_assert_cmphex(agp_command(qts), ==, 0x1f000301);
    qtest_quit(qts);
    unlink(path);
}

/* The "trace" property takes the live switches and no other name. */
static void test_trace(void)
{
    QTestState *qts = qtest_init(MAC99_G4 " -vga none "
                                 "-device ppc-mac-gpu,id=gpu0");
    const char *const refused[] = { "PPCMAC_DIAG", "PPCMAC_NONSENSE", "PATH" };
    QDict *r;

    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': {"
                             " 'path': 'gpu0', 'property': 'trace',"
                             " 'value': 'PPCMAC_BLIT_LOG' } }");
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': 'gpu0', 'property': 'trace' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "PPCMAC_BLIT_LOG");
    qobject_unref(r);

    for (size_t i = 0; i < ARRAY_SIZE(refused); i++) {
        r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                      " 'path': 'gpu0', 'property': 'trace',"
                      " 'value': %s } }", refused[i]);
        g_assert(qdict_haskey(r, "error"));
        qobject_unref(r);
    }

    /* The monitor's form, as the README gives it: no quotes. */
    g_free(qtest_hmp(qts, "qom-set gpu0 trace -PPCMAC_BLIT_LOG"));
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': 'gpu0', 'property': 'trace' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "none");
    qobject_unref(r);
    g_free(qtest_hmp(qts, "qom-set gpu0 trace PPCMAC_BLIT_LOG"));
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': 'gpu0', 'property': 'trace' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "PPCMAC_BLIT_LOG");
    qobject_unref(r);
    qtest_quit(qts);
}

/* The U3 bridge's configuration space; the cycles are Uni-North's. */
#define U3_CFG_ADDR     0xf0800000u
#define U3_CFG_DATA     0xf0c00000u

/*
 * With a 970, qemu-system-ppc64's default, mac99 is a G5: the card and mac-io
 * sit behind U3.  The other tests name a G4; this one takes the default and
 * sees that both are found and that a register of the card answers.
 */
static void test_u3(void)
{
    QTestState *qts = qtest_init("-M mac99 -vga none "
                                 "-device ati-radeon-9700,vgamem_mb=8");
    bool card = false, macio = false;

    for (int devfn = 0; devfn < 256; devfn += 8) {
        uint32_t id;

        le_writel(qts, U3_CFG_ADDR, 0x80000000u | devfn << 8);
        id = le_readl(qts, U3_CFG_DATA);
        macio |= id == 0x0022106bu;                 /* Apple KeyLargo */
        if ((id & 0xffff) == 0x1002) {
            le_writel(qts, U3_CFG_ADDR, 0x80000000u | devfn << 8 | 0x18);
            le_writel(qts, U3_CFG_DATA, MMIO_BASE);             /* BAR 2 */
            le_writel(qts, U3_CFG_ADDR, 0x80000000u | devfn << 8 | 0x04);
            le_writel(qts, U3_CFG_DATA, 0x2);       /* memory space enable */
            card = true;
        }
    }
    g_assert_true(macio);
    g_assert_true(card);
    reg_write(qts, BIOS_0_SCRATCH, 0x12345678);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x12345678);
    qtest_quit(qts);
}

/*
 * A blit out of system memory, over GART pages that are nowhere near one
 * another and one that is missing.
 */
static void test_blit_gart(void)
{
    static const uint32_t at[4] = { 0x300000, 0x200000, 0, 0x280000 };
    QTestState *qts = start();
    const uint32_t dst = 1 * MiB, pitch = 2048;
    uint8_t want[4096], got[4096];

    for (unsigned n = 0; n < 4; n++) {
        qtest_writel(qts, GART_TABLE + 4 * n,
                     at[n] ? bswap32(at[n] | 1) : 0);
        for (unsigned i = 0; at[n] && i < 4096; i += 4) {
            qtest_writel(qts, at[n] + i, n << 24 | i);
        }
    }
    reg_write(qts, AIC_PT_BASE, GART_TABLE);
    reg_write(qts, AIC_LO_ADDR, RING_GPU);
    reg_write(qts, AIC_HI_ADDR, RING_GPU + 0x3fff);
    reg_write(qts, AIC_CTRL, 1);
    qtest_memset(qts, VRAM_BASE + dst, 0x5a, 4 * 4096);

    /* 512 x 8 pixels of 32 bits: the four pages */
    reg_write(qts, 0x1428, (pitch / 64) << 22 | RING_GPU >> 10);
    reg_write(qts, 0x142c, (pitch / 64) << 22 | dst >> 10);
    reg_write(qts, 0x1434, 0);                  /* SRC_Y_X */
    reg_write(qts, 0x1438, 0);                  /* DST_Y_X */
    reg_write(qts, 0x16c0, 3);                  /* DP_CNTL */
    reg_write(qts, 0x146c, 0xccu << 16 | 2u << 24 | 6 << 8 | 3);
    reg_write(qts, 0x1598, 512 << 16 | 8);

    for (unsigned n = 0; n < 4; n++) {
        if (at[n]) {
            qtest_memread(qts, at[n], want, sizeof(want));
        } else {
            memset(want, 0x5a, sizeof(want));
        }
        qtest_memread(qts, VRAM_BASE + dst + 4096 * n, got, sizeof(got));
        g_assert_cmpmem(got, sizeof(got), want, sizeof(want));
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/state/card-migrate", test_card_migrate);
    qtest_add_func("ppc-mac-gpu/state/card-reset", test_card_reset);
    qtest_add_func("ppc-mac-gpu/state/vblank-migrate", test_vblank_migrate);
    qtest_add_func("ppc-mac-gpu/state/blit-narrow", test_blit_narrow);
    qtest_add_func("ppc-mac-gpu/state/gart-reset", test_gart_reset);
    qtest_add_func("ppc-mac-gpu/state/gart-migrate", test_gart_migrate);
    qtest_add_func("ppc-mac-gpu/state/blit-header-migrate",
                   test_blit_header_migrate);
    qtest_add_func("ppc-mac-gpu/state/blit-header-reset",
                   test_blit_header_reset);
    qtest_add_func("ppc-mac-gpu/state/agp-command-reset",
                   test_agp_command_reset);
    qtest_add_func("ppc-mac-gpu/state/agp-command-migrate",
                   test_agp_command_migrate);
    qtest_add_func("ppc-mac-gpu/state/ring-stage-migrate",
                   test_ring_stage_migrate);
    qtest_add_func("ppc-mac-gpu/state/trace", test_trace);
    if (g_str_equal(qtest_get_arch(), "ppc64")) {
        qtest_add_func("ppc-mac-gpu/state/u3", test_u3);
    }
    qtest_add_func("ppc-mac-gpu/state/blit-gart", test_blit_gart);
    return g_test_run();
}
