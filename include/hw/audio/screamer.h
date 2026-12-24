/*
 * QEMU PowerMac Awacs Screamer device support
 *
 * Copyright (c) 2016 Mark Cave-Ayland
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef HW_AUDIO_SCREAMER_H
#define HW_AUDIO_SCREAMER_H

#include "qemu/osdep.h"
#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "hw/ppc/mac_dbdma.h"
#include "qemu/audio.h"

#define TYPE_SCREAMER "screamer"
OBJECT_DECLARE_SIMPLE_TYPE(ScreamerState, SCREAMER)

struct ScreamerState {
    /*< private >*/
    SysBusDevice parent_obj;

    /*< public >*/
    MemoryRegion mem;
    qemu_irq irq;
    qemu_irq dma_tx_irq;
    qemu_irq dma_rx_irq;

    AudioBackend *audio_be;
    SWVoiceOut *voice;
    uint8_t *mixbuf;
    int samples;
    int shift;

    uint32_t wpos;
    uint32_t rpos;
    QEMUTimer *pace_timer;        /* pulls TX DMA at the sample rate */
    int64_t pace_last, pace_frac, pace_idle;
    bool primed;                  /* jitter buffer filled, output running */

    uint32_t rate;
    /*
     * The TX transfer in flight: the DBDMA channel's own, or NULL.  There is
     * no second copy of its address and length.
     */
    DBDMA_io *tx;
    DBDMA_io *tx_io;              /* the TX channel's, for after a load */
    bool tx_busy;                 /* tx != NULL, as migrated */

    uint32_t regs[6];
    uint32_t codec_ctrl_regs[8];
};

void macio_screamer_register_dma(ScreamerState *s, void *dbdma, int txchannel, int rxchannel);

#endif
