/*
 * The copy from a Screamer TX DMA descriptor into the sample ring, as plain
 * C so that tests/audio/test_screamer_ring.c can run it on its own.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_AUDIO_SCREAMER_RING_H
#define HW_AUDIO_SCREAMER_RING_H

#include <stddef.h>
#include <stdint.h>

typedef void (*screamer_read_fn)(void *opaque, uint64_t addr, void *dst,
                                 size_t len);

/*
 * Copies whole frames of 1 << shift bytes from the descriptor at addr, len
 * bytes long, to frame wpos of a ring of ring_frames frames: at most max,
 * and no more than the descriptor holds or the ring has room for behind
 * rpos.  wpos and rpos count frames for ever.  Returns the number copied.
 */
static inline int screamer_ring_fill(uint8_t *ring, int ring_frames, int shift,
                                     uint32_t wpos, uint32_t rpos,
                                     uint64_t addr, int len, int max,
                                     screamer_read_fn read, void *opaque)
{
    uint32_t used = wpos - rpos;
    int frames = len >> shift;

    if (used >= (uint32_t)ring_frames) {
        return 0;
    }
    if (frames > ring_frames - (int)used) {
        frames = ring_frames - (int)used;
    }
    if (frames > max) {
        frames = max;
    }
    for (int done = 0; done < frames;) {
        int at = (wpos + done) % ring_frames;
        int n = frames - done;

        if (n > ring_frames - at) {
            n = ring_frames - at;
        }
        read(opaque, addr + (done << shift), &ring[at << shift], n << shift);
        done += n;
    }
    return frames;
}

#endif
