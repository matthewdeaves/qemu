/*
 * The command processor's way through the ring and through indirect buffers:
 * see r300_cp.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "r300_cp.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define IB_MAX_DEPTH    R300_CP_IB_STREAMS

uint32_t r300_cp_walk(const R300CPOps *ops, uint32_t *data, uint32_t size)
{
    uint32_t i = 0;

    while (i < size) {
        uint32_t hdr = data[i];

        if (r300_pm4_is_runaway(hdr)) {
            ops->runaway(ops->opaque, data, size, i);
            return size;
        }
        /*
         * An incomplete packet stays unconsumed, header included: what is
         * acknowledged as done must have been run.
         */
        if (r300_pm4_packet_dw(hdr) > size - i) {
            ops->incomplete(ops->opaque, data, size, i);
            break;
        }
        i = ops->dispatch(ops->opaque, data, size, i + 1);
    }
    return i;
}

/* As g_malloc(): no memory is the end of the process. */
static uint32_t *dwords(uint32_t n)
{
    uint32_t *p = malloc((size_t)n * 4);

    if (!p) {
        abort();
    }
    return p;
}

/*
 * Walks data in bounded parts, so that one large write of the pointer is not
 * one unbounded parse.  A packet cut by the end of a part is whole in the
 * next one, which starts at it; only no progress at all ends the loop.
 */
static uint32_t walk_parts(const R300CPOps *ops, uint32_t *data,
                           uint32_t total)
{
    uint32_t done = 0;

    while (done < total) {
        uint32_t left = total - done;
        uint32_t n = ops->walk(ops->opaque, data + done,
                               left < R300_CP_RING_BATCH
                               ? left : R300_CP_RING_BATCH);

        if (!n) {
            break;
        }
        done += n;
    }
    return done;
}

static bool ring_run(R300CP *cp, const R300CPOps *ops, uint32_t rb_cntl,
                     uint32_t rptr, uint32_t wptr, R300CPRing *out)
{
    /* RB_BUFSZ is the log2 of the ring's size in quadwords */
    uint32_t bufsz = rb_cntl & 0x3F;
    uint32_t size, mask, count, staged, total, room, done = 0;
    uint32_t *data;

    if (bufsz == 0 || bufsz > 25) {
        return false;
    }
    size = 2u << bufsz;
    mask = size - 1;
    count = (wptr - rptr) & mask;
    if (!count) {
        return false;
    }

    /*
     * A staged packet goes in front of the new dwords.  They are read and
     * walked a batch at a time: a ring can be 256 MB.
     */
    staged = cp->ring_stage_len;
    total = staged + count;
    room = R300_CP_RING_BATCH + R300_CP_PACKET_DW;
    room = total < room ? total : room;
    data = dwords(room);
    memcpy(data, cp->ring_stage_dw, (size_t)staged * 4);
    for (uint32_t got = 0, have = staged; ; ) {
        uint32_t fresh = have;

        /* in runs up to the ring's end, where it wraps to its base */
        while (got < count && have < room) {
            uint32_t at = (rptr + got) & mask;
            uint32_t run = count - got < size - at ? count - got : size - at;

            run = run < room - have ? run : room - have;
            run = run < R300_CP_RING_BATCH ? run : R300_CP_RING_BATCH;
            if (!ops->read_ring(ops->opaque, at, data + have, run)) {
                if (!done) {
                    free(data);
                    return false;
                }
                count = got;            /* what ran stays run */
                total = staged + count;
                break;
            }
            got += run;
            have += run;
        }
        if (ops->ring_fetched && have > fresh) {
            /* the first call has the staged dwords in front */
            fresh = !done && fresh == staged ? 0 : fresh;
            ops->ring_fetched(ops->opaque, data + fresh, have - fresh);
        }

        uint32_t ran = walk_parts(ops, data, have);

        done += ran;
        have -= ran;
        memmove(data, data + ran, (size_t)have * 4);
        if (got >= count || have >= room) {
            break;
        }
    }

    *out = (R300CPRing){
        .ring_size = size, .count = count, .leftover = total - done,
        .consumed = done > staged ? done - staged : 0,
    };
    /*
     * The tail is an incomplete packet.  It stays on the ring for a later
     * write of the pointer to complete, unless it cannot: a packet already
     * staged has left the ring for good, and one write that fills the ring
     * (one slot stays free) without finishing a packet leaves the guest no
     * room for the rest.
     */
    out->staged = out->leftover &&
                  (staged || (!out->consumed && count >= size - 1));
    if (out->staged) {
        assert(out->leftover < R300_CP_PACKET_DW);
        /* the dwords that did not run are at the front */
        memcpy(cp->ring_stage_dw, data, (size_t)out->leftover * 4);
        cp->ring_stage_len = out->leftover;
        out->consumed = count;
    } else {
        cp->ring_stage_len = 0;
    }
    out->rptr = (rptr + out->consumed) & mask;
    free(data);
    return true;
}

bool r300_cp_ring(R300CP *cp, const R300CPOps *ops, uint32_t rb_cntl,
                  uint32_t rptr, uint32_t wptr, R300CPRing *out)
{
    bool ran;

    /*
     * The read pointer has not moved yet while packets run: reading again
     * from inside would replay them for ever.
     */
    if (cp->ring_busy) {
        return false;
    }
    if (!cp->ib_depth) {
        cp->ib_dwords_left = R300_CP_IB_MAX_DWORDS;
    }
    cp->ring_busy = true;
    ran = ring_run(cp, ops, rb_cntl, rptr, wptr, out);
    cp->ring_busy = false;
    return ran;
}

bool r300_cp_ib_enter(R300CP *cp, uint32_t size)
{
    uint32_t cost = size < 16 ? 16 : size;  /* a tiny one costs a fetch too */

    if (!cp->ib_depth && !cp->ring_busy) {
        cp->ib_dwords_left = R300_CP_IB_MAX_DWORDS;
    }
    if (cp->ib_depth >= IB_MAX_DEPTH || cost > cp->ib_dwords_left) {
        return false;
    }
    /* a size the caller refuses is not fetched and costs only the minimum */
    cp->ib_dwords_left -= size > R300_CP_IB_MAX_SIZE ? 16 : cost;
    cp->ib_depth++;
    return true;
}

void r300_cp_ib_leave(R300CP *cp)
{
    cp->ib_depth--;
}

R300CPIB r300_cp_ib(R300CP *cp, const R300CPOps *ops, uint32_t base,
                    uint32_t *data, uint32_t size)
{
    /*
     * The CP parses each level of indirection as one stream: a packet the
     * last buffer of this level ended in goes on in this one, wherever it
     * lies.
     */
    unsigned level = cp->ib_depth ? cp->ib_depth - 1 : 0;
    unsigned s = level < R300_CP_IB_STREAMS ? level : R300_CP_IB_STREAMS - 1;
    R300CPIB r = { .staged = cp->ib_carry_len[s] };
    uint32_t *words = data;

    r.total = r.staged + size;
    /* only a buffer that continues a packet is copied */
    if (r.staged) {
        words = dwords(r.total);
        memcpy(words, cp->ib_carry_dw[s], (size_t)r.staged * 4);
        memcpy(words + r.staged, data, (size_t)size * 4);
    }
    r.jumped = r.staged && base != cp->ib_carry_end[s];
    cp->ib_carry_len[s] = 0;

    r.done = ops->walk(ops->opaque, words, r.total);
    r.consumed = r.done > r.staged ? r.done - r.staged : 0;
    if (r.done < r.total) {
        /* the walk leaves only a packet longer than what is left */
        assert(r.total - r.done < R300_CP_PACKET_DW);
        r.tail_hdr = words[r.done];
        memcpy(cp->ib_carry_dw[s], words + r.done,
               (size_t)(r.total - r.done) * 4);
        cp->ib_carry_len[s] = r.total - r.done;
        cp->ib_carry_end[s] = base + size * 4;
    }
    if (words != data) {
        free(words);
    }
    return r;
}

unsigned r300_cp_drop_carry(R300CP *cp)
{
    unsigned n = 0;

    for (unsigned s = 0; s < R300_CP_IB_STREAMS; s++) {
        n += cp->ib_carry_len[s] != 0;
        cp->ib_carry_len[s] = 0;
    }
    return n;
}

bool r300_cp_stage_valid(const R300CP *cp)
{
    if (cp->ring_stage_len >= R300_CP_PACKET_DW) {
        return false;
    }
    /* something staged is always less than its own packet */
    return !cp->ring_stage_len ||
           cp->ring_stage_len < r300_pm4_packet_dw(cp->ring_stage_dw[0]);
}

bool r300_cp_carry_valid(const R300CP *cp)
{
    for (unsigned s = 0; s < R300_CP_IB_STREAMS; s++) {
        if (cp->ib_carry_len[s] >= R300_CP_PACKET_DW) {
            return false;
        }
    }
    return true;
}
