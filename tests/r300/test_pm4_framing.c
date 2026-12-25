/*
 * PM4 packet lengths and the framing of packets pushed in through the port.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../hw/display/r300/r300_pm4.h"

static void lengths(void)
{
    /* type 0 and 3 carry the count in bits 29:16, one less than the body */
    assert(r300_pm4_packet_dw(0x00000000) == 2);
    assert(r300_pm4_packet_dw(0x00030578) == 5);
    assert(r300_pm4_packet_dw(0x3FFF0000) == 0x4001);
    assert(r300_pm4_packet_dw(0xC0000000) == 2);
    assert(r300_pm4_packet_dw(0xC0050000) == 7);
    assert(r300_pm4_packet_dw(0xFFFFFFFF) == 0x4001);
    /* type 1 is always 3 long, type 2 always 1 */
    assert(r300_pm4_packet_dw(0x40000000) == 3);
    assert(r300_pm4_packet_dw(0x7FFF0000) == 3);
    assert(r300_pm4_packet_dw(0x80000000) == 1);
    assert(r300_pm4_packet_dw(0xBFFFFFFF) == 1);

    assert(r300_pm4_count(0x00000000) == 1);
    assert(r300_pm4_count(0xC0050000) == 6);
    assert(r300_pm4_count(0xFFFFFFFF) == 0x4000);
}

static void data(void)
{
    /* allocated, so that a write one past the end is seen */
    uint32_t *fifo = malloc(4 * 4);
    uint32_t idx = 0, left = 6;

    for (uint32_t i = 0; i < 6; i++) {
        bool done = r300_pm4_pio_data(fifo, 4, &idx, &left, 100 + i);
        assert(done == (i == 5));
        assert(left == 5 - i);
        assert(idx == (i < 4 ? i + 1 : 4));
    }
    for (uint32_t i = 0; i < 4; i++) {
        assert(fifo[i] == 100 + i);
    }
    free(fifo);
}

static void type3(void)
{
    uint32_t *buf = malloc(R300_PM4_PIO_BUF * 4);
    uint32_t fifo[64];

    for (uint32_t i = 0; i < 64; i++) {
        fifo[i] = 0x1000 + i;
    }
    buf[0] = 0x55555555;
    assert(r300_pm4_pio_type3(buf, fifo, 0, 0x28) == 0);
    assert(r300_pm4_pio_type3(buf, fifo, 61, 0x28) == 0);
    assert(buf[0] == 0x55555555);

    assert(r300_pm4_pio_type3(buf, fifo, 1, 0x28) == 2);
    assert(buf[0] == 0xC0002800 && buf[1] == 0x1000);
    assert(r300_pm4_packet_dw(buf[0]) == 2);

    assert(r300_pm4_pio_type3(buf, fifo, 60, 0x28) == 61);
    assert(buf[0] == 0xC03B2800);
    assert(r300_pm4_packet_dw(buf[0]) == 61);
    for (uint32_t i = 0; i < 60; i++) {
        assert(buf[1 + i] == 0x1000 + i);
    }
    free(buf);
}

/* Runaway: only over the low registers, and only past the limit. */
static void runaway(void)
{
    uint32_t n = R300_PM4_RUNAWAY_COUNT;

    assert(n == 1024);
    assert(!r300_pm4_is_runaway((n - 1) << 16));        /* 1024 long */
    assert(r300_pm4_is_runaway(n << 16));               /* 1025 */
    assert(r300_pm4_is_runaway(0x3f800000));            /* 1.0f */
    assert(r300_pm4_is_runaway(0x28000000));
    /* a long upload above the ring registers is a driver's */
    assert(!r300_pm4_is_runaway(0x3fff0000 | (0x0880 >> 2)));
    assert(!r300_pm4_is_runaway(0x3fff0000 | (0x4000 >> 2)));
    /* so is one to a single register, and any type 3 */
    assert(!r300_pm4_is_runaway(0x3f808000));
    assert(!r300_pm4_is_runaway(0xff800000));
    /* the ring registers end below 0x738 */
    assert(r300_pm4_is_runaway(n << 16 | (0x0734 >> 2)));
    assert(!r300_pm4_is_runaway(n << 16 | (0x0738 >> 2)));
}

int main(void)
{
    runaway();
    lengths();
    data();
    type3();
    puts("PM4 framing: PASS");
    return 0;
}
