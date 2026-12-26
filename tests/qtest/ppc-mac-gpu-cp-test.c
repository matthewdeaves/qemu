/*
 * QTest: what a guest can put in the command processor's way.  A command
 * buffer may start another one, and a packet may write any register, the
 * ones that start the processor among them.  Each case here used to recurse
 * until QEMU died or never came back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "ppc-mac-gpu-qtest.h"

#define MM_INDEX            0x0000
#define GPIO_VGA_DDC        0x0060
#define MM_DATA             0x0004
#define BIOS_1_SCRATCH      0x0014
#define CP_RB_RPTR_WR       0x071c
#define CP_ME_CNTL          0x07d0
/* where the device takes ME_HALT from */
#define ME_CNTL_OFFSET      0x0086
#define RB_RPTR_WR_ENA      (1u << 31)
#define CP_RB_RPTR_ADDR     0x070c
#define SCRATCH_UMSK        0x0770
#define SCRATCH_ADDR        0x0774
#define SCRATCH_REG0        0x15e0
#define CP_IB_BASE          0x0738
#define CP_IB_BUFSZ         0x073c


/* Where the tests keep buffers: offsets into video memory, and RAM. */
#define IB_A                0x1000u
#define IB_B                0x4000u
#define IB_C                0x7000u
#define RBBM_SOFT_RESET     0x00f0
#define CP_CSQ_CNTL         0x0740

/* The card reads command dwords big-endian, qtest's own order here. */
static void vram_dwords(QTestState *qts, uint32_t offset,
                        const uint32_t *dw, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        qtest_writel(qts, VRAM_BASE + offset + i * 4, dw[i]);
    }
}

static void kick_ib(QTestState *qts, uint32_t offset, uint32_t dwords)
{
    reg_write(qts, CP_IB_BASE, offset);
    reg_write(qts, CP_IB_BUFSZ, dwords);
}

static void assert_alive(QTestState *qts)
{
    reg_write(qts, BIOS_1_SCRATCH, 0x600dcafe);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x600dcafe);
}

/* Two levels, as the hardware has, still run. */
static void test_ib_nested(void)
{
    QTestState *qts = start();
    const uint32_t outer[] = {
        PACKET0(CP_IB_BASE), IB_B, PACKET0(CP_IB_BUFSZ), 2,
    };
    const uint32_t inner[] = { PACKET0(BIOS_0_SCRATCH), 0x12345678 };

    vram_dwords(qts, IB_A, outer, ARRAY_SIZE(outer));
    vram_dwords(qts, IB_B, inner, ARRAY_SIZE(inner));
    kick_ib(qts, IB_A, ARRAY_SIZE(outer));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x12345678);
    qtest_quit(qts);
}

static void test_ib_starts_itself(void)
{
    QTestState *qts = start();
    const uint32_t ib[] = { PACKET0(CP_IB_BUFSZ), 2 };

    vram_dwords(qts, IB_A, ib, ARRAY_SIZE(ib));
    kick_ib(qts, IB_A, ARRAY_SIZE(ib));
    assert_alive(qts);
    qtest_quit(qts);
}

/*
 * A depth limit alone is not enough: a buffer that starts itself many
 * times over is that number to the power of the depth.
 */
static void test_ib_fans_out(void)
{
    QTestState *qts = start();

    for (unsigned i = 0; i < 512; i++) {
        const uint32_t pkt[] = { PACKET0(CP_IB_BUFSZ), 1024 };

        vram_dwords(qts, IB_A + i * 8, pkt, ARRAY_SIZE(pkt));
    }
    kick_ib(qts, IB_A, 1024);
    assert_alive(qts);

    /* The next submission starts with a full allowance again. */
    const uint32_t after[] = { PACKET0(BIOS_0_SCRATCH), 0xfeedface };
    vram_dwords(qts, IB_B, after, ARRAY_SIZE(after));
    kick_ib(qts, IB_B, ARRAY_SIZE(after));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0xfeedface);
    qtest_quit(qts);
}

/*
 * A guest that sets the ring up again, in the order Linux's r100 does it:
 * the words left in the ring from before are not run.
 */
static void test_ring_restart(void)
{
    QTestState *qts = start();
    const uint32_t first[] = { PACKET0(BIOS_0_SCRATCH), 1 };
    const uint32_t left[] = { PACKET0(BIOS_0_SCRATCH), 0x0badf00d };
    const uint32_t next[] = { PACKET0(BIOS_1_SCRATCH), 3 };

    for (unsigned i = 0; i < ARRAY_SIZE(first); i++) {
        qtest_writel(qts, RING_PHYS + i * 4, first[i]);
        qtest_writel(qts, RING_PHYS + (100 + i) * 4, left[i]);
    }
    ring_setup(qts);
    reg_write(qts, CP_RB_WPTR, 2);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 1);

    /* the pointer cannot be set while the enable bit is off */
    reg_write(qts, CP_RB_RPTR_WR, 7);
    g_assert_cmpuint(reg_read(qts, CP_RB_RPTR_WR), ==, 7);
    g_assert_cmpuint(reg_read(qts, CP_RB_RPTR), ==, 2);

    reg_write(qts, CP_CSQ_CNTL, 0);
    reg_write(qts, CP_RB_CNTL, 8);
    reg_write(qts, CP_RB_BASE, RING_GPU);
    reg_write(qts, CP_RB_CNTL, 8 | RB_RPTR_WR_ENA);
    reg_write(qts, CP_RB_RPTR_WR, 0);
    reg_write(qts, CP_RB_WPTR, 0);
    reg_write(qts, CP_RB_CNTL, 8);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 1);
    g_assert_cmpuint(reg_read(qts, CP_RB_RPTR), ==, 0);

    for (unsigned i = 0; i < ARRAY_SIZE(next); i++) {
        qtest_writel(qts, RING_PHYS + i * 4, next[i]);
    }
    /* single step on the chip; here the write is only counted */
    reg_write(qts, CP_ME_CNTL, 0);
    reg_write(qts, CP_RB_WPTR, 2);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 3);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 1);
    qtest_quit(qts);
}

/* A packet in the ring moves the ring's own write pointer. */
static void test_ring_kicks_itself(void)
{
    QTestState *qts = start();
    const uint32_t ring[] = {
        PACKET0(CP_RB_WPTR), 4, PACKET0(BIOS_0_SCRATCH), 0x0badf00d,
    };

    for (unsigned i = 0; i < ARRAY_SIZE(ring); i++) {
        qtest_writel(qts, RING_PHYS + i * 4, ring[i]);
    }
    ring_setup(qts);
    reg_write(qts, CP_RB_WPTR, 2);
    assert_alive(qts);
    qtest_quit(qts);
}

/* MM_INDEX aimed at MM_DATA: the indirect access must not chase itself. */
static void test_mm_index_on_itself(void)
{
    QTestState *qts = start();

    reg_write(qts, MM_INDEX, MM_DATA);
    reg_write(qts, MM_DATA, 1);
    reg_read(qts, MM_DATA);
    assert_alive(qts);
    qtest_quit(qts);
}

/*
 * MM_INDEX need not be a multiple of 4: an access of four bytes then runs
 * off the end of a register that is read and written by the byte.
 */
static void test_mm_index_unaligned(void)
{
    QTestState *qts = start();

    reg_write(qts, MM_INDEX, GPIO_VGA_DDC + 1);
    reg_write(qts, MM_DATA, 0);
    reg_read(qts, MM_DATA);
    assert_alive(qts);
    qtest_quit(qts);
}

/*
 * A driver cuts its stream into buffers without regard to packets: a draw
 * and the register writes around it, cut at every dword over two and over
 * three buffers, must give the picture and the registers of the uncut one.
 * The state is that of a captured Quartz draw (tests/r300), the quad 16
 * pixels wide.
 */
#define DRAW_TARGET     0x001ee000u
#define DRAW_TEXTURE    0x003dc000u
#define DRAW_PITCH      (832 * 4)
#define DRAW_ROWS       16

typedef struct {
    uint32_t dw[1024];
    unsigned n;
} Stream;

static void emit(Stream *st, uint32_t dw)
{
    g_assert_cmpuint(st->n, <, ARRAY_SIZE(st->dw));
    st->dw[st->n++] = dw;
}

static void emit_float(Stream *st, float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    emit(st, u);
}

/* The registers, then the vertex program and its constants by the port. */
static void draw_state(Stream *st)
{
    g_autofree char *path = g_test_build_filename(G_TEST_DIST, "..", "r300",
                                                  "qe_draw1_full.txt", NULL);
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    int mode = 0;

    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    lines = g_strsplit(text, "\n", -1);
    for (unsigned k = 0; lines[k]; k++) {
        unsigned a, v, i, d[4];
        float c[4];

        if (strstr(lines[k], "PVS code")) {
            mode = 1;
        } else if (strstr(lines[k], "PVS constants")) {
            mode = 2;
        } else if (mode == 0 && sscanf(lines[k], " %x %x", &a, &v) == 2) {
            if (a != 0x2200) {
                emit(st, PACKET0(a));
                emit(st, v);
            }
        } else if (mode == 1 && sscanf(lines[k], " %u: %x %x %x %x", &i,
                                       &d[0], &d[1], &d[2], &d[3]) == 5) {
            emit(st, PACKET0(0x2200));
            emit(st, i);
            emit(st, 3u << 16 | 0x8000 | PACKET0(0x2208));
            for (unsigned j = 0; j < 4; j++) {
                emit(st, d[j]);
            }
        } else if (mode == 2 && sscanf(lines[k], " c%u %f %f %f %f", &i,
                                       &c[0], &c[1], &c[2], &c[3]) == 5) {
            emit(st, PACKET0(0x2200));
            emit(st, 512 + i);
            emit(st, 3u << 16 | 0x8000 | PACKET0(0x2208));
            for (unsigned j = 0; j < 4; j++) {
                emit_float(st, c[j]);
            }
        }
    }
}

/*
 * A solid 2D fill of 8 by 16 pixels at x in the target.  Linux has no
 * renderer for the 3D draw, which is parsed and no more: the fills are what
 * makes the picture there.
 */
static void emit_fill(Stream *st, unsigned x, uint32_t colour)
{
    emit(st, 0xc0049a00);               /* CNTL_PAINT_MULTI, 5 dwords */
    emit(st, 0x00f006d2);               /* solid, 32 bit, pitch here */
    emit(st, (DRAW_PITCH / 64) << 22 | DRAW_TARGET >> 10);
    emit(st, colour);
    emit(st, x << 16);
    emit(st, 8 << 16 | DRAW_ROWS);
}

static void draw_stream(Stream *st)
{
    static const float corner[4][2] = {
        { 0, 0 }, { 16, 0 }, { 16, 16 }, { 0, 16 },
    };

    emit(st, PACKET0(BIOS_0_SCRATCH));
    emit(st, 0x11111111);
    emit_fill(st, 0, 0xff336699);
    emit(st, 0xc0303500);               /* 3D_DRAW_IMMD_2 */
    emit(st, 0x0004003d);               /* four vertices, a quad */
    for (unsigned i = 0; i < 4; i++) {
        const float v[12] = {
            corner[i][0], corner[i][1], 0, 1,
            i & 1, i >> 1, 1, 1,
            corner[i][0], corner[i][1], 0, 1,
        };

        for (unsigned j = 0; j < 12; j++) {
            emit_float(st, v[j]);
        }
    }
    emit(st, 0x80000000);
    emit_fill(st, 8, 0xffcc8844);
    emit(st, PACKET0(BIOS_0_SCRATCH));
    emit(st, 0x22222222);
    emit(st, PACKET0(BIOS_1_SCRATCH));
    emit(st, 0x33333333);
}

static void submit(QTestState *qts, uint32_t offset, const uint32_t *dw,
                   unsigned n)
{
    vram_dwords(qts, offset, dw, n);
    kick_ib(qts, offset, n);
}

/* Draw on a cleared target, the stream cut at a and b (b = n: at a only). */
static void draw_cut(QTestState *qts, const Stream *st, unsigned a,
                     unsigned b, uint8_t *picture)
{
    qtest_memset(qts, VRAM_BASE + DRAW_TARGET, 0, DRAW_ROWS * DRAW_PITCH);
    reg_write(qts, BIOS_0_SCRATCH, 0);
    reg_write(qts, BIOS_1_SCRATCH, 0);
    /* the pieces lie apart: the carry must not depend on the address */
    submit(qts, IB_A, st->dw, a);
    if (b > a) {
        submit(qts, IB_B, st->dw + a, b - a);
    }
    if (st->n > b) {
        submit(qts, IB_C, st->dw + b, st->n - b);
    }
    qtest_memread(qts, VRAM_BASE + DRAW_TARGET, picture,
                  DRAW_ROWS * DRAW_PITCH);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x22222222);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x33333333);
}

/*
 * The guest's large buffers: 80000 dwords in scattered pages of RAM, seen
 * through the GART, with a draw across their end and another quad's floats
 * behind it in the next buffer.
 */
#define LARGE_DW        80000u
#define LARGE_PAGES     ((LARGE_DW * 4 + 4095) / 4096)

static void cut_large(QTestState *qts, const Stream *draw,
                      const uint8_t *whole, uint8_t *cut)
{
    static const unsigned into[] = { 1, 3, 5, 9, 11, 33, 58, 62 };
    g_autofree uint32_t *big = g_new(uint32_t, LARGE_PAGES * 1024);
    uint32_t table[LARGE_PAGES];
    Stream tail;

    for (unsigned i = 0; i < LARGE_PAGES; i++) {
        table[i] = cpu_to_le32((RING_PHYS + (LARGE_PAGES - 1 - i) * 4096) | 1);
    }
    qtest_memwrite(qts, GART_TABLE, table, sizeof(table));
    reg_write(qts, AIC_PT_BASE, GART_TABLE);
    reg_write(qts, AIC_LO_ADDR, RING_GPU);
    reg_write(qts, AIC_HI_ADDR, RING_GPU + LARGE_PAGES * 4096 - 1);
    reg_write(qts, AIC_CTRL, 1);

    for (unsigned c = 0; c < ARRAY_SIZE(into); c++) {
        unsigned k = into[c];

        for (unsigned i = 0; i < LARGE_PAGES * 1024; i++) {
            big[i] = cpu_to_be32(0x80000000);
        }
        for (unsigned i = 0; i < k; i++) {
            big[LARGE_DW - k + i] = cpu_to_be32(draw->dw[i]);
        }
        for (unsigned i = 0; i < LARGE_PAGES; i++) {
            qtest_memwrite(qts, RING_PHYS + (LARGE_PAGES - 1 - i) * 4096,
                           big + i * 1024, 4096);
        }
        /* the rest of the draw, and the same again behind it */
        tail.n = 0;
        for (unsigned i = k; i < draw->n; i++) {
            emit(&tail, draw->dw[i]);
        }
        for (unsigned i = 0; i < draw->n; i++) {
            emit(&tail, draw->dw[i]);
        }
        qtest_memset(qts, VRAM_BASE + DRAW_TARGET, 0, DRAW_ROWS * DRAW_PITCH);
        reg_write(qts, BIOS_0_SCRATCH, 0);
        reg_write(qts, BIOS_1_SCRATCH, 0);
        kick_ib(qts, RING_GPU, LARGE_DW);
        submit(qts, IB_B, tail.dw, tail.n);
        qtest_memread(qts, VRAM_BASE + DRAW_TARGET, cut,
                      DRAW_ROWS * DRAW_PITCH);
        g_assert_cmpmem(cut, DRAW_ROWS * DRAW_PITCH,
                        whole, DRAW_ROWS * DRAW_PITCH);
        g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x22222222);
        g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x33333333);
    }
    reg_write(qts, AIC_CTRL, 0);
}

static void test_ib_cut_anywhere(void)
{
    static const uint32_t regs[] = {
        0x2080, 0x20b0, 0x20b4, 0x4e28, 0x4e38, 0x4f00, 0x4540,
    };
    QTestState *qts = start();
    g_autofree uint8_t *whole = g_malloc(DRAW_ROWS * DRAW_PITCH);
    g_autofree uint8_t *cut = g_malloc(DRAW_ROWS * DRAW_PITCH);
    uint32_t before[ARRAY_SIZE(regs)];
    Stream state = { .n = 0 }, draw = { .n = 0 };
    unsigned lit = 0;

    draw_state(&state);
    draw_stream(&draw);
    qtest_memset(qts, VRAM_BASE + DRAW_TEXTURE, 0xff, 256 * 1024);
    submit(qts, IB_A, state.dw, state.n);
    for (unsigned r = 0; r < ARRAY_SIZE(regs); r++) {
        before[r] = reg_read(qts, regs[r]);
    }

    draw_cut(qts, &draw, draw.n, draw.n, whole);
    for (unsigned i = 0; i < DRAW_ROWS * DRAW_PITCH; i++) {
        lit += whole[i] != 0;
    }
    g_assert_cmpuint(lit, >, 16 * 16);  /* something was drawn */

    for (unsigned a = 1; a < draw.n; a++) {
        /* two buffers (b == a), then three with every second cut */
        for (unsigned b = a; b < draw.n; b++) {
            draw_cut(qts, &draw, a, b == a ? draw.n : b, cut);
            g_assert_cmpmem(cut, DRAW_ROWS * DRAW_PITCH,
                            whole, DRAW_ROWS * DRAW_PITCH);
        }
    }
    for (unsigned r = 0; r < ARRAY_SIZE(regs); r++) {
        g_assert_cmphex(reg_read(qts, regs[r]), ==, before[r]);
    }

    cut_large(qts, &draw, whole, cut);

    /* The state itself, cut: the draw state arrives whole all the same. */
    for (unsigned a = 1; a < state.n; a++) {
        submit(qts, IB_A, state.dw, a);
        submit(qts, IB_B, state.dw + a, state.n - a);
        for (unsigned r = 0; r < ARRAY_SIZE(regs); r++) {
            g_assert_cmphex(reg_read(qts, regs[r]), ==, before[r]);
        }
    }
    draw_cut(qts, &draw, draw.n, draw.n, cut);
    g_assert_cmpmem(cut, DRAW_ROWS * DRAW_PITCH,
                    whole, DRAW_ROWS * DRAW_PITCH);
    qtest_quit(qts);
}

/* A reset, or the queues switched off, ends the waiting for a packet. */
static void test_ib_carry_dropped(void)
{
    static const struct {
        uint32_t reg, val;
    } ways[] = {
        { RBBM_SOFT_RESET, 1 }, { CP_CSQ_CNTL, 0 }, { CP_RB_BASE, 0x1000 },
        { CP_RB_CNTL, 9 },
    };
    QTestState *qts = start();
    const uint32_t half[] = { PACKET0(BIOS_0_SCRATCH) };
    const uint32_t next[] = { PACKET0(BIOS_1_SCRATCH), 0x0badcafe };

    for (unsigned i = 0; i < ARRAY_SIZE(ways); i++) {
        reg_write(qts, BIOS_0_SCRATCH, 0);
        reg_write(qts, BIOS_1_SCRATCH, 0);
        submit(qts, IB_A, half, ARRAY_SIZE(half));
        reg_write(qts, ways[i].reg, ways[i].val);
        submit(qts, IB_B, next, ARRAY_SIZE(next));
        g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x0badcafe);
        g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0);
    }
    /* with none of them, the next buffer's first dword ends the packet */
    reg_write(qts, BIOS_1_SCRATCH, 0);
    submit(qts, IB_A, half, ARRAY_SIZE(half));
    submit(qts, IB_B, next, ARRAY_SIZE(next));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, next[0]);
    qtest_quit(qts);
}

/*
 * A packet held in the card belongs to the ring as it was set up: a reset
 * or a new ring forgets it, and what then lies at the read pointer is read
 * as a header again.  A write that leaves the ring's size alone does not.
 */
static void test_ring_stage_dropped(void)
{
    static const struct {
        uint32_t reg, val;
        bool dropped;
    } ways[] = {
        { RBBM_SOFT_RESET, 1, true },
        { CP_RB_BASE, RING_GPU, true },
        { CP_RB_CNTL, 9, true },
        { CP_RB_RPTR, 0, true },
        { CP_RB_CNTL, 8 | 0x100, false },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(ways); i++) {
        QTestState *qts = start();
        uint32_t rptr, mask;

        ring_setup(qts);
        stage_long_packet(qts);
        reg_write(qts, ways[i].reg, ways[i].val);
        rptr = reg_read(qts, CP_RB_RPTR);
        mask = (2u << (reg_read(qts, CP_RB_CNTL) & 0x3f)) - 1;
        qtest_writel(qts, RING_PHYS + rptr * 4, PACKET0(BIOS_0_SCRATCH));
        qtest_writel(qts, RING_PHYS + ((rptr + 1) & mask) * 4, 0xfeedface);
        reg_write(qts, CP_RB_WPTR, (rptr + 2) & mask);
        g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==,
                        ways[i].dropped ? 0xfeedface : 0);
        qtest_quit(qts);
    }
}

/* The read pointer set through RPTR_WR forgets the packet too. */
static void test_ring_stage_rptr_wr(void)
{
    QTestState *qts = start();

    ring_setup(qts);
    stage_long_packet(qts);
    reg_write(qts, CP_RB_CNTL, 8 | RB_RPTR_WR_ENA);
    reg_write(qts, CP_RB_RPTR_WR, 0);
    qtest_writel(qts, RING_PHYS, PACKET0(BIOS_0_SCRATCH));
    qtest_writel(qts, RING_PHYS + 4, 0xfeedface);
    reg_write(qts, CP_RB_WPTR, 2);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0xfeedface);
    qtest_quit(qts);
}

/* A machine reset does as well. */
static void test_ring_stage_reset(void)
{
    QTestState *qts = start();

    ring_setup(qts);
    stage_long_packet(qts);
    qtest_system_reset(qts);
    map_card(qts);
    ring_setup(qts);
    qtest_writel(qts, RING_PHYS, PACKET0(BIOS_0_SCRATCH));
    qtest_writel(qts, RING_PHYS + 4, 0xfeedface);
    reg_write(qts, CP_RB_WPTR, 2);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0xfeedface);
    qtest_quit(qts);
}

/* What was queued while the engine was halted runs when it starts again. */
static void set_me_cntl(QTestState *qts, uint32_t val)
{
    /* the offset is not a multiple of 4: only MM_INDEX writes it whole */
    reg_write(qts, MM_INDEX, ME_CNTL_OFFSET);
    reg_write(qts, MM_DATA, val);
}

static void test_ring_halt_resume(void)
{
    QTestState *qts = start();

    ring_setup(qts);
    set_me_cntl(qts, 1u << 28);
    qtest_writel(qts, RING_PHYS, PACKET0(BIOS_0_SCRATCH));
    qtest_writel(qts, RING_PHYS + 4, 0xfeedface);
    reg_write(qts, CP_RB_WPTR, 2);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0);
    g_assert_cmpuint(reg_read(qts, CP_RB_RPTR), ==, 0);
    set_me_cntl(qts, 0);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0xfeedface);
    g_assert_cmpuint(reg_read(qts, CP_RB_RPTR), ==, 2);
    qtest_quit(qts);
}

/* Data read as a header writes nothing, and nothing after it runs. */
static void test_ib_runaway(void)
{
    QTestState *qts = start();
    uint32_t ib[64] = { PACKET0(BIOS_0_SCRATCH), 0x600d, 0x3f800000 };

    for (unsigned i = 3; i + 1 < ARRAY_SIZE(ib); i += 2) {
        ib[i] = PACKET0(BIOS_1_SCRATCH);
        ib[i + 1] = 0x0bad;
    }
    ib[ARRAY_SIZE(ib) - 1] = 0x80000000;
    reg_write(qts, BIOS_1_SCRATCH, 0x1234);
    submit(qts, IB_A, ib, ARRAY_SIZE(ib));
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x600d);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x1234);
    assert_alive(qts);
    qtest_quit(qts);
}

/*
 * The buffers a guest's driver (Mac OS X 10.4, Quake) was seen to hand over
 * when its ring was then overwritten: the lengths, offsets and headers from
 * the dump, the vertices and register writes between them made up here.
 */
#define MC_FB_LOCATION  0x0148
#define ONE             0x3f800000u

/* Scratch writes up to n dwords, an odd one left filled with a NOP. */
static void filler(uint32_t *b, unsigned from, unsigned to)
{
    for (; from + 1 < to; from += 2) {
        b[from] = PACKET0(BIOS_0_SCRATCH);
        b[from + 1] = 0x0f111;
    }
    if (from < to) {
        b[from] = 0x80000000;
    }
}

static void assert_untouched(QTestState *qts, const uint32_t *regs)
{
    g_assert_cmphex(reg_read(qts, MC_FB_LOCATION), ==, regs[0]);
    g_assert_cmphex(reg_read(qts, AIC_CTRL), ==, regs[1]);
    g_assert_cmphex(reg_read(qts, CP_RB_CNTL), ==, regs[2]);
    g_assert_cmphex(reg_read(qts, CP_RB_BASE), ==, regs[3]);
}

static void test_ib_hang_replayed(void)
{
    /* draws cut at a buffer's end: misses 5, 12 and 17 */
    static const struct {
        unsigned size, at, missing;
        uint32_t hdr;
    } cuts[] = {
        { 920, 814, 88, 0xc0c03500 },
        { 712, 526, 8, 0xc0c03500 },
        { 5440, 5394, 4, 0xc0303500 },
    };
    /* miss 4: two headers that should stand at 22 and 23 are NOPs */
    static const uint32_t hole[] = {
        0x000010e9, 0x0000001c, 0x000013d1, 0, 0x000013d5, 0, 0x000110ec,
        0x00b405a0, 0x00bc25e0, 0x000010f4, 0x0000aaaa, 0x000105bb, 0,
        0x00410040, 0x80000000, 0x00001393, 0, 0x000005c8, 0x00020000,
        0x80000000, 0x80000000, 0x80000000, 0x80000000, 0x80000000,
        ONE, ONE, ONE, ONE, 0x42800000, 0, 0, ONE,
    };
    /* miss 8: the first header's place holds 28000000; miss 9: 1.0 */
    static const uint32_t headless[][8] = {
        { 0x28000000, 0, 0x01db0331, 0x0000050b, 0x4d00288c, 0x0000082c,
          0x0000043f, 0x00000887 },
        { ONE, 0x80000000, 0x80000000, 0x80000000, 0x80000000, 0x80000000,
          0x80000000, 0x80000000 },
    };
    QTestState *qts = start();
    g_autofree uint32_t *first = g_new(uint32_t, 5440);
    uint32_t next[160], regs[4];

    regs[0] = reg_read(qts, MC_FB_LOCATION);
    regs[1] = reg_read(qts, AIC_CTRL);
    regs[2] = reg_read(qts, CP_RB_CNTL);
    regs[3] = reg_read(qts, CP_RB_BASE);

    for (unsigned c = 0; c < ARRAY_SIZE(cuts); c++) {
        unsigned here = cuts[c].size - cuts[c].at;
        unsigned n = cuts[c].missing;

        /* the lengths in the dump agree with the header's own */
        g_assert_cmpuint(here + n, ==, (cuts[c].hdr >> 16 & 0x3fff) + 2);
        filler(first, 0, cuts[c].at);
        first[cuts[c].at] = cuts[c].hdr;
        first[cuts[c].at + 1] = (here + n - 2) / 12 << 16 | 0x3d;
        for (unsigned i = cuts[c].at + 2; i < cuts[c].size; i++) {
            first[i] = ONE;
        }
        for (unsigned i = 0; i < n; i++) {
            next[i] = ONE;
        }
        next[n] = PACKET0(BIOS_1_SCRATCH);
        next[n + 1] = 0x600d0000 + c;
        reg_write(qts, BIOS_1_SCRATCH, 0);
        submit(qts, IB_A, first, cuts[c].size);
        submit(qts, IB_C + 0x8000, next, n + 2);
        g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x600d0000 + c);
        assert_untouched(qts, regs);
    }

    /* what nothing explains yet: dropped from there on, nothing written */
    filler(first, 0, 232);
    memcpy(first, hole, sizeof(hole));
    for (unsigned i = ARRAY_SIZE(hole); i < 56; i++) {
        first[i] = ONE;
    }
    reg_write(qts, BIOS_0_SCRATCH, 0x5afe);
    submit(qts, IB_A, first, 232);
    assert_untouched(qts, regs);
    g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x5afe);
    for (unsigned c = 0; c < ARRAY_SIZE(headless); c++) {
        filler(first, 0, 920);
        memcpy(first, headless[c], sizeof(headless[c]));
        submit(qts, IB_A, first, 920);
        assert_untouched(qts, regs);
        g_assert_cmphex(reg_read(qts, BIOS_0_SCRATCH), ==, 0x5afe);
    }
    /* and none of it is waited for: the next buffer starts on a header */
    next[0] = PACKET0(BIOS_1_SCRATCH);
    next[1] = 0x0000a11e;
    submit(qts, IB_B, next, 2);
    g_assert_cmphex(reg_read(qts, BIOS_1_SCRATCH), ==, 0x0000a11e);
    qtest_quit(qts);
}

/*
 * Addresses the guest chooses that end outside video memory.  Behind it is
 * the host's memory: each of these used to write there.
 */
static void test_depth_clear_beyond_vram(void)
{
    QTestState *qts = start();
    const uint32_t ib[] = {
        PACKET0(0x1c24), VRAM_SIZE + 0x1000,     /* RB3D_DEPTHOFFSET */
        PACKET0(0x1c28), 64,                     /* RB3D_DEPTHPITCH */
        0xc0023200, 0, 1, 0,                     /* 3D_CLEAR_ZMASK */
    };

    submit(qts, IB_A, ib, ARRAY_SIZE(ib));
    assert_alive(qts);
    qtest_quit(qts);
}

static void test_scratch_writeback_wraps(void)
{
    QTestState *qts = start();

    reg_write(qts, SCRATCH_UMSK, 1);
    reg_write(qts, SCRATCH_ADDR, 0xfffffffc);
    reg_write(qts, SCRATCH_REG0, 0x1234);
    assert_alive(qts);
    qtest_quit(qts);
}

static void test_rptr_writeback_wraps(void)
{
    QTestState *qts = start();

    reg_write(qts, CP_RB_RPTR_ADDR, 0xfffffffc);
    assert_alive(qts);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ppc-mac-gpu/cp/ib-nested", test_ib_nested);
    qtest_add_func("ppc-mac-gpu/cp/ib-starts-itself", test_ib_starts_itself);
    qtest_add_func("ppc-mac-gpu/cp/ib-fans-out", test_ib_fans_out);
    qtest_add_func("ppc-mac-gpu/cp/ring-kicks-itself", test_ring_kicks_itself);
    qtest_add_func("ppc-mac-gpu/cp/ring-restart", test_ring_restart);
    qtest_add_func("ppc-mac-gpu/cp/mm-index-on-itself",
                   test_mm_index_on_itself);
    qtest_add_func("ppc-mac-gpu/cp/mm-index-unaligned",
                   test_mm_index_unaligned);
    qtest_add_func("ppc-mac-gpu/cp/ib-hang-replayed", test_ib_hang_replayed);
    qtest_add_func("ppc-mac-gpu/cp/ib-cut-anywhere", test_ib_cut_anywhere);
    qtest_add_func("ppc-mac-gpu/cp/ib-carry-dropped", test_ib_carry_dropped);
    qtest_add_func("ppc-mac-gpu/cp/ib-runaway", test_ib_runaway);
    qtest_add_func("ppc-mac-gpu/cp/ring-stage-dropped",
                   test_ring_stage_dropped);
    qtest_add_func("ppc-mac-gpu/cp/ring-stage-rptr-wr",
                   test_ring_stage_rptr_wr);
    qtest_add_func("ppc-mac-gpu/cp/ring-stage-reset", test_ring_stage_reset);
    qtest_add_func("ppc-mac-gpu/cp/ring-halt-resume", test_ring_halt_resume);
    qtest_add_func("ppc-mac-gpu/cp/depth-clear-beyond-vram",
                   test_depth_clear_beyond_vram);
    qtest_add_func("ppc-mac-gpu/cp/scratch-writeback-wraps",
                   test_scratch_writeback_wraps);
    qtest_add_func("ppc-mac-gpu/cp/rptr-writeback-wraps",
                   test_rptr_writeback_wraps);
    return g_test_run();
}
