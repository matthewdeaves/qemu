/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The command processor's way through the ring and through indirect buffers
 * (hw/display/r300/r300_cp.c), with a card that only writes down what it was
 * given.  A packet that is not all there must never count as done: what the
 * read pointer passes must have been run or be kept in the card.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../hw/display/r300/r300_cp.h"

#define DRAW        0xc0303500u     /* 3D_DRAW_IMMD_2, 49 body dwords */
#define NOP         0x80000000u
#define RING_MAX    262144

static R300CP cp;
static uint32_t ring_mem[RING_MAX], ring_size;
static bool unreadable, rerun_inside;
static unsigned executed, draws, incompletes, runaways, writes, fetched;
static uint32_t last_hdr, draw_body, reg[16], value[16];

static const R300CPOps ops;

static uint32_t dispatch(void *opaque, uint32_t *data, uint32_t size,
                         uint32_t at)
{
    uint32_t hdr = data[at - 1], n = r300_pm4_packet_dw(hdr) - 1;

    assert(n <= size - at);                 /* only whole packets */
    executed++;
    last_hdr = hdr;
    if (hdr == DRAW) {
        draws++;
        for (uint32_t k = 0; k < n; k++) {
            draw_body = draw_body * 31 + data[at + k];
        }
    } else if (hdr >> 30 == 0) {
        for (uint32_t k = 0; k < n && writes < 16; k++) {
            reg[writes] = ((hdr & 0x7fff) + (hdr & 0x8000 ? 0 : k)) * 4;
            value[writes++] = data[at + k];
        }
    }
    /* a packet that writes a ring register while the ring is read */
    if (rerun_inside) {
        R300CPRing r;

        assert(!r300_cp_ring(&cp, &ops, 10, 0, 2, &r));
    }
    return at + n;
}

static void incomplete(void *opaque, const uint32_t *data, uint32_t size,
                       uint32_t at)
{
    assert(r300_pm4_packet_dw(data[at]) > size - at);
    incompletes++;
}

static void runaway(void *opaque, const uint32_t *data, uint32_t size,
                    uint32_t at)
{
    assert(r300_pm4_is_runaway(data[at]));
    runaways++;
}

static uint32_t walk(void *opaque, uint32_t *data, uint32_t size)
{
    return r300_cp_walk(&ops, data, size);
}

static bool read_ring(void *opaque, uint32_t offset, uint32_t *dst,
                      uint32_t n)
{
    assert(offset + n <= ring_size);        /* never across the wrap */
    assert(n <= R300_CP_RING_BATCH);        /* nor a ring's worth at once */
    memcpy(dst, ring_mem + offset, (size_t)n * 4);
    return !unreadable;
}

static void ring_fetched(void *opaque, const uint32_t *data, uint32_t n)
{
    fetched += n;
}

static const R300CPOps ops = {
    .dispatch = dispatch, .incomplete = incomplete, .runaway = runaway,
    .walk = walk, .read_ring = read_ring, .ring_fetched = ring_fetched,
};

static void forget(void)
{
    executed = draws = incompletes = runaways = writes = fetched = 0;
    last_hdr = draw_body = 0;
}

static void start(uint32_t size)
{
    memset(&cp, 0, sizeof(cp));
    memset(ring_mem, 0, sizeof(ring_mem));
    ring_size = size;
    unreadable = rerun_inside = false;
    forget();
}

/* CP_RB_CNTL for the ring under test */
static uint32_t cntl(void)
{
    uint32_t bufsz = 0;

    while ((2u << bufsz) != ring_size) {
        bufsz++;
        assert(bufsz <= 25);
    }
    return bufsz;
}

static uint32_t run(uint32_t *data, uint32_t n)
{
    forget();
    return r300_cp_walk(&ops, data, n);
}

static R300CPRing ring(uint32_t rptr, uint32_t wptr)
{
    R300CPRing r = { 0 };

    assert(r300_cp_ring(&cp, &ops, cntl(), rptr, wptr, &r));
    assert(r.rptr == ((rptr + r.consumed) & (ring_size - 1)));
    return r;
}

/*
 * A type-0 packet of 4 registers, cut after its first body dword: the other
 * three must not be read as headers (0x00010052 among them would move
 * MC_FB_LOCATION).
 */
static void split_packets(void)
{
    uint32_t t0[] = { 0x00030578, 0x11111111, 0x0000aaaa, 0x000105bb,
                      0xdeadbeef, 0x00000600, 0x600d0000 };
    uint32_t t3[] = { 0xc0020000, 1, 2, 3 };
    uint32_t t1[] = { 0x7fff0000, 0xaaaaaaaa, 0xbbbbbbbb,
                      0x00000700, 0x700d0000 };
    uint32_t tail[] = { 0x00000600, 0x600d0000, 0x00030578, 1, 2, 3, 4 };

    start(1024);
    assert(run(t0, 2) == 0 && !executed && incompletes == 1);
    assert(run(t0, 7) == 7 && executed == 2 && last_hdr == 0x00000600);

    assert(run(t3, 1) == 0 && !executed);       /* the header alone */
    assert(run(t3, 3) == 0 && !executed);
    assert(run(t3, 4) == 4 && executed == 1);

    assert(run(t1, 2) == 0 && !executed);       /* type 1 has two */
    assert(run(t1, 5) == 5 && executed == 2 && last_hdr == 0x00000700);

    assert(run(t1, 0) == 0 && !executed);

    /* a whole packet and a cut one: only the whole one counts */
    assert(run(tail, 4) == 2 && executed == 1);
    assert(run(tail + 2, 2) == 0 && !executed);
    assert(run(tail + 2, 5) == 5 && executed == 1 && last_hdr == 0x00030578);
}

/* A draw cut at each inner place, by the ring's wrap and by two writes. */
static void draw_cut_in_the_ring(void)
{
    uint32_t want = 0;

    for (uint32_t k = 0; k < 49; k++) {
        want = want * 31 + (0x3f800000u + k);
    }
    for (int wrap = 0; wrap < 2; wrap++) {
        for (uint32_t cut = 1; cut < 50; cut++) {
            uint32_t at;
            R300CPRing r;

            start(1024);
            at = wrap ? ring_size - cut : 100;
            ring_mem[at] = DRAW;
            for (uint32_t k = 0; k < 49; k++) {
                ring_mem[(at + 1 + k) % ring_size] = 0x3f800000u + k;
            }
            r = ring(at, (at + 50) % ring_size);
            assert(draws == 1 && draw_body == want && r.consumed == 50);
            assert(fetched == 50);

            forget();
            r = ring(at, (at + cut) % ring_size);
            assert(!draws && r.rptr == at && r.leftover == cut && !r.staged);
            assert(!cp.ring_stage_len);
            r = ring(r.rptr, (at + 50) % ring_size);
            assert(draws == 1 && draw_body == want && r.consumed == 50);
        }
    }
}

/* One write of the pointer longer than one walk: all of it runs. */
static void long_batches(void)
{
    R300CPRing r;
    uint32_t at = R300_CP_RING_BATCH - 2;

    start(RING_MAX);
    for (uint32_t i = 0; i < R300_CP_RING_BATCH + 1; i++) {
        ring_mem[i] = NOP;
    }
    r = ring(0, R300_CP_RING_BATCH + 1);
    assert(r.consumed == R300_CP_RING_BATCH + 1);
    assert(executed == r.consumed);

    /* a packet cut by the end of the first part */
    start(RING_MAX);
    for (uint32_t i = 0; i < at; i++) {
        ring_mem[i] = NOP;
    }
    ring_mem[at] = 0x00010578;
    ring_mem[at + 3] = 0x00000600;
    r = ring(0, at + 5);
    assert(r.consumed == at + 5 && executed == at + 2);
    assert(last_hdr == 0x00000600 && incompletes == 1);
}

/*
 * A packet one dword longer than the ring can show: it leaves the ring for
 * the card, and stays there however small the writes that complete it are.
 */
static void packet_longer_than_the_ring(void)
{
    uint32_t hdr = 0xc0000000u | (0x3fffu << 16);
    uint32_t at = 16380, mask, count;
    R300CPRing r;

    start(16384);
    mask = ring_size - 1;
    count = ring_size - 1;
    assert(r300_pm4_packet_dw(hdr) == count + 2);
    ring_mem[at] = hdr;
    r = ring(at, (at + count) & mask);
    assert(r.staged && r.consumed == count && r.leftover == count);
    assert(r.count == count && r.ring_size == ring_size);
    assert(!executed && cp.ring_stage_len == count);
    assert(r300_cp_stage_valid(&cp));

    r = ring(r.rptr, (r.rptr + 1) & mask);
    assert(r.staged && r.consumed == 1 && !executed);
    assert(cp.ring_stage_len == count + 1 && r300_cp_stage_valid(&cp));
    r = ring(r.rptr, (r.rptr + 1) & mask);
    assert(!r.staged && r.consumed == 1 && !cp.ring_stage_len);
    assert(executed == 1 && last_hdr == hdr);

    /* a write that fills the ring but completes a packet waits instead */
    start(16);
    ring_mem[0] = NOP;
    ring_mem[1] = 0xc0ff0000;
    r = ring(0, 15);
    assert(!r.staged && r.consumed == 1 && r.leftover == 14);
}

/* Nothing to do, no ring, a ring that cannot be read, a read inside one. */
static void ring_refused(void)
{
    R300CPRing r;

    start(1024);
    assert(!r300_cp_ring(&cp, &ops, 0, 0, 2, &r));
    assert(!r300_cp_ring(&cp, &ops, 26, 0, 2, &r));
    assert(!r300_cp_ring(&cp, &ops, cntl(), 5, 5, &r));
    unreadable = true;
    assert(!r300_cp_ring(&cp, &ops, cntl(), 0, 2, &r));
    assert(!executed && !fetched && !cp.ring_busy);
    unreadable = false;
    ring_mem[0] = 0x00000600;
    rerun_inside = true;
    r = ring(0, 2);
    assert(executed == 1 && r.consumed == 2 && !cp.ring_busy);
}

/* How deep buffers may nest and how much one submission may run. */
static void ib_bounds(void)
{
    start(1024);
    for (unsigned i = 0; i < R300_CP_IB_STREAMS; i++) {
        assert(r300_cp_ib_enter(&cp, 16));
    }
    assert(!r300_cp_ib_enter(&cp, 16));
    for (unsigned i = 0; i < R300_CP_IB_STREAMS; i++) {
        r300_cp_ib_leave(&cp);
    }
    assert(!cp.ib_depth);

    /* each outermost buffer starts a new allowance */
    assert(r300_cp_ib_enter(&cp, 1));
    assert(cp.ib_dwords_left == R300_CP_IB_MAX_DWORDS - 16);
    cp.ib_dwords_left = 100;
    assert(!r300_cp_ib_enter(&cp, 101));
    assert(r300_cp_ib_enter(&cp, 100) && !cp.ib_dwords_left);
    r300_cp_ib_leave(&cp);
    assert(!r300_cp_ib_enter(&cp, 0));
    r300_cp_ib_leave(&cp);
    assert(r300_cp_ib_enter(&cp, R300_CP_IB_MAX_SIZE + 1));
    assert(cp.ib_dwords_left == R300_CP_IB_MAX_DWORDS - 16);
    r300_cp_ib_leave(&cp);

    /* from the ring, the allowance is the ring write's */
    cp.ring_busy = true;
    cp.ib_dwords_left = 20;
    assert(r300_cp_ib_enter(&cp, 16) && cp.ib_dwords_left == 4);
    r300_cp_ib_leave(&cp);
    assert(!r300_cp_ib_enter(&cp, 16));
}

/* One buffer, as the card submits it. */
static R300CPIB ib(uint32_t base, uint32_t *data, uint32_t size)
{
    R300CPIB r;

    assert(r300_cp_ib_enter(&cp, size));
    r = r300_cp_ib(&cp, &ops, base, data, size);
    r300_cp_ib_leave(&cp);
    return r;
}

/*
 * A buffer as a guest submitted it: 151 dwords of NOP, then the header of
 * a packet whose body came with a later buffer.
 */
static void ib_boundary(void)
{
    static const uint32_t tail[] = {
        0x00000000, 0x000005c8, 0x00020000, NOP, NOP, NOP, NOP, NOP
    };
    static uint32_t memory[752];
    uint32_t pkt[] = { 0x00000600, 0xfeedbeef };
    uint32_t small[8] = { 0x00000601, 0xabcdef01,
                          NOP, NOP, NOP, NOP, NOP, NOP };
    R300CPIB r;

    start(1024);
    for (unsigned i = 0; i < 752; i++) {
        memory[i] = NOP;
    }
    memory[0] = 0xc0951000;
    memory[151] = 0x00001393;
    memcpy(memory + 152, tail, sizeof(tail));

    r = ib(0x10034b20, memory, 152);
    assert(!writes && r.done == 151 && r.consumed == 151);
    assert(r.total == 152 && !r.staged && r.tail_hdr == 0x00001393);
    assert(cp.ib_carry_len[0] == 1);
    assert(cp.ib_carry_end[0] == 0x10034b20 + 152 * 4);

    /*
     * A ring packet in between runs, and does not take the header.  What
     * another level of indirection ran does not either.
     */
    forget();
    assert(r300_cp_walk(&ops, pkt, 2) == 2 && writes == 1);
    assert(r300_cp_ib_enter(&cp, 1));
    r = ib(0x10000020, small, 8);
    r300_cp_ib_leave(&cp);
    assert(!r.staged && writes == 2 && value[1] == 0xabcdef01);
    assert(cp.ib_carry_len[0] == 1);

    /* the next buffer of the level takes it, wherever it lies */
    cp.ib_carry_len[0] = 0;
    forget();
    r = ib(0x10034d80, memory + 152, 600);
    assert(!r.staged && r.done == 600 && writes == 4);
    assert(reg[0] == 0 && value[0] == 0x000005c8 && value[3] == NOP);

    /* all 160 dwords at once: both register writes are whole */
    forget();
    r = ib(0x10034b20, memory, 160);
    assert(r.done == 160 && writes == 2);
    assert(reg[0] == 0x4e4c && value[0] == 0);
    assert(reg[1] == 0x1720 && value[1] == 0x00020000);
}

/*
 * The draw at the end of a buffer, cut at each place: it runs once, when the
 * next buffer has brought the rest.
 */
static void draw_cut_between_buffers(void)
{
    static uint32_t first[256], next[600];

    for (unsigned cut = 1; cut < 50; cut++) {
        R300CPIB r;
        uint32_t size = 152 + cut;

        start(1024);
        for (unsigned i = 0; i < 256; i++) {
            first[i] = NOP;
        }
        first[152] = DRAW;
        for (unsigned i = 1; i < 50; i++) {
            first[152 + i] = 0x3f800000;
        }
        first[202] = 0x00000601;
        first[203] = 0xabcdef01;
        for (unsigned i = 0; i < 600; i++) {
            next[i] = size + i < 256 ? first[size + i] : NOP;
        }

        r = ib(0x10034b20, first, size);
        assert(!draws && r.done == 152 && cp.ib_carry_len[0] == cut);
        forget();
        r = ib(0x10034d80, next, 600);
        assert(draws == 1 && writes == 1 && value[0] == 0xabcdef01);
        assert(r.staged == cut && r.total == cut + 600);
        assert(r.done == r.total && r.consumed == 600);
        assert(r.jumped == (0x10034b20 + size * 4 != 0x10034d80));
        assert(!cp.ib_carry_len[0]);
    }
}

/* A packet longer than two buffers together is carried over both. */
static void carry_over_two_buffers(void)
{
    uint32_t a[] = { DRAW, 1, 2 }, b[] = { 3, 4 };
    R300CPIB r;

    start(1024);
    r = ib(0x1000, a, 3);
    assert(!r.done && !r.consumed && cp.ib_carry_len[0] == 3);
    r = ib(0x100c, b, 2);
    assert(!r.jumped && r.staged == 3 && !r.done && !r.consumed);
    assert(cp.ib_carry_len[0] == 5 && cp.ib_carry_end[0] == 0x1014);
    assert(r300_cp_drop_carry(&cp) == 1 && !cp.ib_carry_len[0]);
    assert(r300_cp_drop_carry(&cp) == 0);
}

/* A header that is none drops the rest and keeps nothing. */
static void runaway_header(void)
{
    uint32_t data[8] = { 0x3f800000, 0x601, 0x601, 0x601,
                         0x601, 0x601, 0x601, 0x601 };
    R300CPIB r;

    start(1024);
    r = ib(0x10000020, data, 8);
    assert(runaways == 1 && !executed && r.done == 8 && r.consumed == 8);
    assert(!cp.ib_carry_len[0]);
    /* a long upload above the ring registers is a header like any other */
    data[0] = 0x3fff0000 | (0x4000 >> 2);
    r = ib(0x10000020, data, 8);
    assert(runaways == 1 && !r.done && cp.ib_carry_len[0] == 8);
}

/* What a snapshot may bring back. */
static void restored_state(void)
{
    start(1024);
    assert(r300_cp_stage_valid(&cp) && r300_cp_carry_valid(&cp));
    cp.ring_stage_dw[0] = DRAW;
    cp.ring_stage_len = 49;
    assert(r300_cp_stage_valid(&cp));
    cp.ring_stage_len = 50;         /* the whole packet: never staged */
    assert(!r300_cp_stage_valid(&cp));
    cp.ring_stage_len = R300_CP_PACKET_DW;
    assert(!r300_cp_stage_valid(&cp));
    for (unsigned s = 0; s < R300_CP_IB_STREAMS; s++) {
        cp.ib_carry_len[s] = R300_CP_PACKET_DW - 1;
        assert(r300_cp_carry_valid(&cp));
        cp.ib_carry_len[s] = R300_CP_PACKET_DW;
        assert(!r300_cp_carry_valid(&cp));
        cp.ib_carry_len[s] = 0;
    }
}

int main(void)
{
    split_packets();
    draw_cut_in_the_ring();
    long_batches();
    packet_longer_than_the_ring();
    ring_refused();
    ib_bounds();
    ib_boundary();
    draw_cut_between_buffers();
    carry_over_two_buffers();
    runaway_header();
    restored_state();
    puts("CP ring and indirect buffers: PASS");
    return 0;
}
