/*
 * QTest: the ppc-mac-gpu scan-out must stay inside video memory, whatever
 * pitch, mode and offset the guest asks for.  Each case used to read past
 * the end of VRAM and crash.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "ppc-mac-gpu-qtest.h"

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

/* The red, green and blue of pixel (x, y) of a 640x480 screendump. */
static uint32_t shown(QTestState *qts, unsigned x, unsigned y)
{
    g_autofree char *path = NULL, *data = NULL;
    int fd = g_file_open_tmp("scanout-XXXXXX.ppm", &path, NULL);
    const char *head = "P6\n640 480\n255\n";
    const uint8_t *p;
    gsize len;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{ 'execute': 'screendump',"
                             "  'arguments': { 'filename': %s } }", path);
    g_assert(g_file_get_contents(path, &data, &len, NULL));
    unlink(path);
    g_assert_cmpuint(len, ==, strlen(head) + 640 * 480 * 3);
    g_assert(g_str_has_prefix(data, head));
    p = (const uint8_t *)data + strlen(head) + (y * 640 + x) * 3;
    return p[0] << 16 | p[1] << 8 | p[2];
}

/*
 * A refresh swaps only what was written: what is shown must still follow
 * the guest, row by row and across a page flip.
 */
static void test_changed_rows(void)
{
    QTestState *qts = start();
    const uint32_t row = 640 * 4, frame = row * 480;

    set_mode(qts, 640, 480, PIX_32BPP, 640, 0);
    qtest_memset(qts, VRAM_BASE, 0, 2 * frame);
    qtest_writel(qts, VRAM_BASE + 10 * row, 0x112233);
    g_assert_cmphex(shown(qts, 0, 10), ==, 0x112233);

    qtest_writel(qts, VRAM_BASE + 400 * row + 4, 0x445566);
    g_assert_cmphex(shown(qts, 1, 400), ==, 0x445566);
    g_assert_cmphex(shown(qts, 0, 10), ==, 0x112233);
    qtest_writel(qts, VRAM_BASE + 10 * row, 0x778899);
    g_assert_cmphex(shown(qts, 0, 10), ==, 0x778899);

    qtest_writel(qts, VRAM_BASE + frame, 0xabcdef);
    reg_write(qts, CRTC_OFFSET, frame);
    g_assert_cmphex(shown(qts, 0, 0), ==, 0xabcdef);
    g_assert_cmphex(shown(qts, 0, 10), ==, 0);
    reg_write(qts, CRTC_OFFSET, 0);
    g_assert_cmphex(shown(qts, 0, 10), ==, 0x778899);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/scanout/crtc-pitch", test_crtc_pitch);
    qtest_add_func("ppc-mac-gpu/scanout/8bpp-tail", test_8bpp_tail);
    qtest_add_func("ppc-mac-gpu/scanout/blit-pitch", test_blit_pitch);
    qtest_add_func("ppc-mac-gpu/scanout/changed-rows", test_changed_rows);
    return g_test_run();
}
