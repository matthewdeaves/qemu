/*
 * QTest: the ppc-mac-gpu scan-out must stay inside video memory, whatever
 * pitch, mode and offset the guest asks for.  Each case used to read past
 * the end of VRAM and crash.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define UNIN_CFG_ADDR   0xf2800000u
#define UNIN_CFG_DATA   0xf2c00000u

#define VRAM_BASE       0x84000000u
#define MMIO_BASE       0x88000000u
#define VRAM_SIZE       (8 * MiB)

#define CRTC_GEN_CNTL        0x0050
#define CRTC_H_TOTAL_DISP    0x0200
#define CRTC_V_TOTAL_DISP    0x0208
#define CRTC_OFFSET          0x0224
#define CRTC_PITCH           0x022c
#define SRC_PITCH_OFFSET     0x1428
#define DST_PITCH_OFFSET     0x142c
#define SRC_Y_X              0x1434
#define DST_Y_X              0x1438
#define DP_GUI_MASTER_CNTL   0x146c
#define DST_WIDTH_HEIGHT     0x1598
#define DP_CNTL              0x16c0

#define CRTC_ON         ((1u << 25) | (1u << 24))
#define PIX_8BPP        (2u << 8)
#define PIX_32BPP       (6u << 8)

/* PCI and these registers are little-endian; qtest is in target order. */
static void le_writel(QTestState *qts, uint32_t addr, uint32_t val)
{
    qtest_writel(qts, addr, bswap32(val));
}

static uint32_t le_readl(QTestState *qts, uint32_t addr)
{
    return bswap32(qtest_readl(qts, addr));
}

static void cfg_write(QTestState *qts, int devfn, int reg, uint32_t val)
{
    le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | devfn << 8 | reg);
    le_writel(qts, UNIN_CFG_DATA, val);
}

static void reg_write(QTestState *qts, uint32_t reg, uint32_t val)
{
    le_writel(qts, MMIO_BASE + reg, val);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-M mac99 -vga none "
                                 "-device ppc-mac-gpu,vgamem_mb=8");
    int devfn;

    for (devfn = 0; devfn < 256; devfn += 8) {
        le_writel(qts, UNIN_CFG_ADDR, 0x80000000u | devfn << 8);
        if ((le_readl(qts, UNIN_CFG_DATA) & 0xffff) == 0x1002) {
            cfg_write(qts, devfn, 0x10, VRAM_BASE);     /* BAR 0 */
            cfg_write(qts, devfn, 0x18, MMIO_BASE);     /* BAR 2 */
            cfg_write(qts, devfn, 0x04, 0x6);
            return qts;
        }
    }
    g_assert_not_reached();
}

static void set_mode(QTestState *qts, unsigned w, unsigned h, uint32_t pix,
                     uint32_t pitch_pixels, uint32_t offset)
{
    reg_write(qts, CRTC_H_TOTAL_DISP, (w / 8 - 1) << 16);
    reg_write(qts, CRTC_V_TOTAL_DISP, (h - 1) << 16);
    reg_write(qts, CRTC_PITCH, pitch_pixels / 8);
    reg_write(qts, CRTC_OFFSET, offset);
    reg_write(qts, CRTC_GEN_CNTL, CRTC_ON | pix);
}

/* screendump runs the device's display update; QEMU must survive it. */
static void scan_out(QTestState *qts)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("scanout-XXXXXX.ppm", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{ 'execute': 'screendump',"
                             "  'arguments': { 'filename': %s } }", path);
    unlink(path);
}

/* The largest CRTC_PITCH: far more than 8 MB for 480 rows. */
static void test_crtc_pitch(void)
{
    QTestState *qts = start();

    set_mode(qts, 640, 480, PIX_32BPP, 0x7ff * 8, 0);
    scan_out(qts);
    qtest_quit(qts);
}

/*
 * 8 bpp is shown through a 32 bpp surface, so a frame that just fits at
 * one byte a pixel is read past its last row.
 */
static void test_8bpp_tail(void)
{
    QTestState *qts = start();

    set_mode(qts, 640, 480, PIX_8BPP, 640, VRAM_SIZE - 640 * 480);
    scan_out(qts);
    qtest_quit(qts);
}

/* A screen-sized blit to the front buffer teaches the scan-out its pitch. */
static void test_blit_pitch(void)
{
    QTestState *qts = start();
    uint32_t pitch_64 = 255;            /* 16320 bytes: x 768 > 8 MB */

    set_mode(qts, 1024, 768, PIX_32BPP, 1024, 0);
    scan_out(qts);

    reg_write(qts, SRC_PITCH_OFFSET, pitch_64 << 22 | (4 * MiB) >> 10);
    reg_write(qts, DST_PITCH_OFFSET, pitch_64 << 22);
    reg_write(qts, SRC_Y_X, 0);
    reg_write(qts, DST_Y_X, 0);
    reg_write(qts, DP_CNTL, 3);
    /* SRCCOPY from video memory, explicit source and destination pitch */
    reg_write(qts, DP_GUI_MASTER_CNTL, 0xccu << 16 | 2u << 24 | 3);
    reg_write(qts, DST_WIDTH_HEIGHT, 256 << 16 | 256);
    scan_out(qts);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/scanout/crtc-pitch", test_crtc_pitch);
    qtest_add_func("ppc-mac-gpu/scanout/8bpp-tail", test_8bpp_tail);
    qtest_add_func("ppc-mac-gpu/scanout/blit-pitch", test_blit_pitch);
    return g_test_run();
}
