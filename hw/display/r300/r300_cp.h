/*
 * The command processor's way through the ring and through indirect buffers,
 * as plain C.  What the card does with a packet, how it reads the guest's
 * memory and what it logs come in as callbacks, so that
 * tests/r300/test_cp_walk.c runs the same code on its own.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_DISPLAY_R300_CP_H
#define HW_DISPLAY_R300_CP_H

#include <stdbool.h>
#include <stdint.h>

#include "r300_pm4.h"

#define R300_CP_PACKET_DW       16385   /* the longest packet */
#define R300_CP_IB_STREAMS      4       /* as deep as buffers may nest */
#define R300_CP_IB_MAX_SIZE     0x100000u
/*
 * A guest may have a command buffer start itself, or start others without
 * end: bound the depth, and the dwords of one outermost submission.
 */
#define R300_CP_IB_MAX_DWORDS   (16 * 1024 * 1024)
/* One walk over ring data takes at most this much. */
#define R300_CP_RING_BATCH      65536

/* What the processor keeps from one register write to the next. */
typedef struct R300CP {
    /*
     * The start of a ring packet longer than the ring can hold: its dwords
     * are taken off the ring so that the guest can write the rest.  Zero
     * length when nothing is staged.  Migrated.
     */
    uint32_t ring_stage_dw[R300_CP_PACKET_DW - 1];
    uint32_t ring_stage_len;
    /*
     * A driver cuts its stream into buffers without regard to packets.  Per
     * level of indirection, the start of a packet that the last buffer
     * ended in, and where that buffer ended.  Migrated.
     */
    uint32_t ib_carry_dw[R300_CP_IB_STREAMS][R300_CP_PACKET_DW];
    uint32_t ib_carry_len[R300_CP_IB_STREAMS];
    uint32_t ib_carry_end[R300_CP_IB_STREAMS];
    /* All zero whenever no register write is in progress: not migrated. */
    unsigned ib_depth;
    uint32_t ib_dwords_left;    /* allowance of one outermost submission */
    bool ring_busy;
} R300CP;

typedef struct R300CPOps {
    void *opaque;
    /* One whole packet, its header at data[at - 1]; returns the next one's */
    uint32_t (*dispatch)(void *opaque, uint32_t *data, uint32_t size,
                         uint32_t at);
    /* The packet at data[at] is not all there: it is left where it is. */
    void (*incomplete)(void *opaque, const uint32_t *data, uint32_t size,
                       uint32_t at);
    /* data[at] is no header: the rest of the buffer is dropped. */
    void (*runaway)(void *opaque, const uint32_t *data, uint32_t size,
                    uint32_t at);
    /* r300_cp_walk() with whatever the device does around it */
    uint32_t (*walk)(void *opaque, uint32_t *data, uint32_t size);
    /* n dwords of the ring from dword offset; false if unreadable */
    bool (*read_ring)(void *opaque, uint32_t offset, uint32_t *dst,
                      uint32_t n);
    /* what the ring handed over, before any of it runs; may be NULL */
    void (*ring_fetched)(void *opaque, const uint32_t *data, uint32_t n);
} R300CPOps;

/* Runs the whole packets of data; returns the dwords they took. */
uint32_t r300_cp_walk(const R300CPOps *ops, uint32_t *data, uint32_t size);

typedef struct R300CPRing {
    uint32_t ring_size;     /* dwords */
    uint32_t count;         /* published by the write pointer */
    uint32_t consumed;      /* of those, how far the read pointer moves */
    uint32_t leftover;      /* dwords of an incomplete packet at the end */
    bool staged;            /* ... kept in the card */
    uint32_t rptr;          /* the new read pointer */
} R300CPRing;

/*
 * Runs what lies in the ring between the two pointers.  False, and the read
 * pointer is to stay, if there is nothing to do, the ring is being read
 * already (a packet in it wrote a ring register), or it cannot be read.
 */
bool r300_cp_ring(R300CP *cp, const R300CPOps *ops, uint32_t rb_cntl,
                  uint32_t rptr, uint32_t wptr, R300CPRing *out);

/*
 * Takes one more level of indirection for a buffer of size dwords; false if
 * it is nested too deep or the submission too long.  Each true wants one
 * r300_cp_ib_leave().
 */
bool r300_cp_ib_enter(R300CP *cp, uint32_t size);
void r300_cp_ib_leave(R300CP *cp);

typedef struct R300CPIB {
    uint32_t staged;        /* dwords of the last buffer's packet, in front */
    uint32_t total;         /* staged and this buffer */
    uint32_t done;          /* of total, walked */
    uint32_t consumed;      /* of this buffer, walked */
    uint32_t tail_hdr;      /* header of what is kept, if done < total */
    bool jumped;            /* the last buffer did not end where this starts */
} R300CPIB;

/* Runs one buffer fetched from base, between enter and leave. */
R300CPIB r300_cp_ib(R300CP *cp, const R300CPOps *ops, uint32_t base,
                    uint32_t *data, uint32_t size);

/* The CP is reset or set up anew: how many buffer tails are forgotten. */
unsigned r300_cp_drop_carry(R300CP *cp);

/* Whether restored state is one the code above could have left. */
bool r300_cp_stage_valid(const R300CP *cp);
bool r300_cp_carry_valid(const R300CP *cp);

#endif
