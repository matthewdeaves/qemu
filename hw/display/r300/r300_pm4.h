/*
 * PM4 packet framing for the ati-radeon-9700 command processor, as plain C
 * so that tests/r300/test_pm4_framing.c can run it on its own.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_DISPLAY_R300_PM4_H
#define HW_DISPLAY_R300_PM4_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The longest type-3 packet the port-pushed path builds, header included */
#define R300_PM4_PIO_BUF 61

/*
 * Total dwords (header + body) a PM4 packet occupies in the stream, purely
 * from its header -- shared by every caller that must know whether a
 * packet fits before touching it (qemu#1).
 *
 * Type 1 (legacy) is always 2 fixed body dwords -- bits [29:16] there are a
 * register index, not a count, unlike type 0/3.
 */
static inline uint32_t r300_pm4_packet_dw(uint32_t hdr)
{
    uint32_t type = hdr >> 30;

    if (type == 2) {
        return 1;
    }
    if (type == 1) {
        return 3;
    }
    return ((hdr >> 16) & 0x3FFF) + 2;
}

/* The N+1 count field of a type-0 or type-3 header */
static inline uint32_t r300_pm4_count(uint32_t hdr)
{
    return ((hdr >> 16) & 0x3FFF) + 1;
}

/*
 * A type-0 header whose run starts below the ring registers, goes past the
 * memory controller's (0x148 up to 0x738) and is longer than any driver
 * writes there is data read as a header: the stream was lost before it.
 *
 * A stopgap, not how the chip behaves: it is here until the header word
 * that is missing in front of such data is explained (seen as NOPs where a
 * draw should start, and as 28000000 where 000105bb belongs).
 */
#define R300_PM4_RUNAWAY_COUNT 1024

static inline bool r300_pm4_is_runaway(uint32_t hdr)
{
    uint32_t first = (hdr & 0x7FFF) * 4;
    uint32_t count = r300_pm4_count(hdr);

    return hdr >> 30 == 0 && !(hdr & 0x8000) &&
           count > R300_PM4_RUNAWAY_COUNT &&
           first < 0x738 && first + count * 4 > 0x148;
}

/*
 * One body dword of a packet pushed in through the port: keeps it if there
 * is room, and returns true when it was the last one.  *left must not be 0.
 */
static inline bool r300_pm4_pio_data(uint32_t *fifo, uint32_t cap,
                                     uint32_t *idx, uint32_t *left,
                                     uint32_t val)
{
    if (*idx < cap) {
        fifo[(*idx)++] = val;
    }
    return --*left == 0;
}

/*
 * Puts a type-3 header in front of a body that was pushed in through the
 * port.  Returns the packet's length, or 0 for a body that is empty or
 * longer than 60 dwords, which is dropped.
 */
static inline uint32_t r300_pm4_pio_type3(uint32_t buf[R300_PM4_PIO_BUF],
                                          const uint32_t *fifo, uint32_t ndw,
                                          uint32_t opcode)
{
    if (ndw == 0 || ndw > R300_PM4_PIO_BUF - 1) {
        return 0;
    }
    buf[0] = (3U << 30) | ((ndw - 1) << 16) | (opcode << 8);
    memcpy(&buf[1], fifo, ndw * 4);
    return ndw + 1;
}

#endif
