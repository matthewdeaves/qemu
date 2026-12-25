/* SPDX-License-Identifier: GPL-2.0-or-later */
/* R300 clear scissor coordinates are inclusive and biased by 1440. */
#ifndef R300_CLEAR_H
#define R300_CLEAR_H
#include <stdint.h>

/*
 * End of what an AA resolve reads of a multisampled colour buffer: it takes
 * 4 bytes a pixel up to column x1 and row y1, a row being every sample's
 * line (`row` bytes).  For a buffer of fewer bytes a pixel the last row is
 * longer than the buffer's own.
 */
static inline uint64_t r300_resolve_src_end(uint64_t row, uint32_t x1,
                                            uint32_t y1)
{
    uint64_t last = (uint64_t)x1 * 4;

    return y1 ? (y1 - 1) * row + (last > row ? last : row) : 0;
}

static inline uint64_t r300_clear_bytes(uint32_t scissor_br, uint64_t pitch,
                                        uint32_t samples, uint64_t offset,
                                        uint64_t vram_size)
{
    uint32_t bottom = (scissor_br >> 13) & 0x1fff;
    /* At offset == vram_size nothing is left either way. */
    if (bottom < 1440 || !pitch || !samples ||
        offset >= vram_size) { /* mull-ignore: cxx_ge_to_gt */
        return 0;
    }
    uint64_t rows = (uint64_t)(bottom - 1440 + 1) * samples;
    uint64_t available = (vram_size - offset) / pitch;
    if (rows > available) { /* mull-ignore: cxx_gt_to_ge, equal is equal */
        rows = available;
    }
    return rows * pitch;
}
#endif
