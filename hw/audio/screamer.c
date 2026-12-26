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

#include "qemu/osdep.h"
#include "qemu/audio.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/audio/screamer.h"
#include "hw/core/qdev-properties.h"
#include "qemu/timer.h"
#include "hw/ppc/mac_dbdma.h"
#include "system/system.h"
#include "qemu/cutils.h"
#include "qemu/log.h"
#include "qemu/typedefs.h"
#include "screamer_ring.h"

/* debug screamer */
//#define DEBUG_SCREAMER

#ifdef DEBUG_SCREAMER
#define SCREAMER_DPRINTF(fmt, ...)                                  \
    do { printf("SCREAMER: " fmt , ## __VA_ARGS__); } while (0)
#else
#define SCREAMER_DPRINTF(fmt, ...)
#endif

/* chip registers */
#define SND_CTRL_REG   0x0
#define CODEC_CTRL_REG 0x1
#define CODEC_STAT_REG 0x2
#define CLIP_CNT_REG   0x3
#define BYTE_SWAP_REG  0x4
#define FRAME_CNT_REG  0x5

#define CODEC_CTRL_MASKECMD        (0x1 << 24)
#define CODEC_CTRL1_RECALIBRATE    0x4

#define CODEC_STAT_MANUFACTURER_CRYSTAL    0x100
#define CODEC_STAT_AWACS_REVISION          0x3000
#define CODEC_STAT_MASK_VALID              (0x1 << 22) 

/* Audio */
static const char *s_spk = "screamer";

/*
 * mixbuf is a ring of s->samples frames; wpos/rpos count frames written by
 * DMA and consumed by the audio backend (wpos - rpos = queued).  DMA refills
 * whenever there is room and the callback drains what is queued, so output
 * never alternates between a full buffer and an empty one.  The old scheme -
 * a buffer the size of one backend period that DMA could only refill once
 * it was completely drained - left a gap every period (crackling, far worse
 * when the guest was busy).
 */
/*
 * Keep only a small lead over real time: Mac OS X's audio engine times the
 * stream from DMA progress (it timestamps each wrap of its circular buffer),
 * so letting DMA run hundreds of ms ahead stalls it (dropouts).
 */
#define SCREAMER_RING_FRAMES 8192       /* ~186 ms at 44.1 kHz */
/* Jitter buffer: start (and restart after an underrun) with this much queued,
 * so the backend's timer and the DMA pacing timer can drift in phase. */
#define SCREAMER_PRIME_MS 40

static struct {
    int64_t last;
    uint64_t pulled, written, underruns, zero_runs, zero_frames, reads[16];
    int zr;
} sdbg;

static int sdbg_on = -1;                /* PPCMAC_SCREAMER_DEBUG=1: per-second stats */

static void sdbg_tick(ScreamerState *s)
{
    if (sdbg_on < 0) {
        sdbg_on = getenv("PPCMAC_SCREAMER_DEBUG") != NULL;
    }
    if (!sdbg_on) {
        return;
    }
    int64_t now = qemu_clock_get_ms(QEMU_CLOCK_REALTIME);
    if (now - sdbg.last >= 1000) {
        qemu_log("screamer: pulled %" PRIu64 " written %" PRIu64 " underruns %"
                 PRIu64 " dma-silent-runs %" PRIu64 " (%" PRIu64 " frames) queued %d\n",
                 sdbg.pulled, sdbg.written, sdbg.underruns, sdbg.zero_runs,
                 sdbg.zero_frames, (int)(s->wpos - s->rpos));
        qemu_log("screamer: reads");
        for (int r = 0; r < 16; r++) {
            if (sdbg.reads[r]) {
                qemu_log(" r%d=%" PRIu64, r, sdbg.reads[r]);
            }
        }
        qemu_log("\n");
        memset(&sdbg, 0, sizeof(sdbg));
        sdbg.last = now;
    }
}

static void screamer_dma_read(void *opaque, uint64_t addr, void *dst,
                              size_t len)
{
    dma_memory_read(&address_space_memory, addr, dst, len,
                    MEMTXATTRS_UNSPECIFIED);
}

/* Move up to max frames of the current TX descriptor into the ring. */
static int pmac_screamer_tx_transfer(ScreamerState *s, int max)
{
    DBDMA_io *io = s->tx;
    int samples;

    /*
     * A tail shorter than a frame can never be played.  Finish the command,
     * or the pacing loop comes back to it for ever.  It counts as one frame
     * so that a ring of nothing but such commands is paced like any other.
     */
    if (io->len < (1 << s->shift)) {
        io->addr += io->len;
        io->len = 0;
        s->tx = NULL;
        io->dma_end(io);
        return 1;
    }

    samples = screamer_ring_fill(s->mixbuf, s->samples, s->shift,
                                 s->wpos, s->rpos, io->addr, io->len, max,
                                 screamer_dma_read, NULL);
    SCREAMER_DPRINTF("DMA actually transferred 0x%x, wpos is %d\n", samples << s->shift, s->wpos);
    s->regs[FRAME_CNT_REG] += samples;   /* frames "played": DMA-paced time */
    sdbg.pulled += samples;
    for (int k = 0; sdbg_on > 0 && k < samples; k++) {
        const uint8_t *f = &s->mixbuf[((s->wpos + k) % s->samples) << s->shift];
        int16_t l = (int16_t)((f[0] << 8) | f[1]);
        if (l > -200 && l < 200) {
            if (++sdbg.zr == 64) {
                sdbg.zero_runs++;
            }
            sdbg.zero_frames++;
        } else {
            sdbg.zr = 0;
        }
    }

    io->addr += (samples << s->shift);
    io->len -= (samples << s->shift);
    s->wpos += samples;

    /* Continue DBDMA if we have completed the transfer, otherwise defer */
    if (io->len == 0 && samples) {
        SCREAMER_DPRINTF("-> End of transfer\n");
        s->tx = NULL;                   /* dma_end may start the next */
        io->dma_end(io);
    }
    return samples;
}

/*
 * The real Screamer consumes TX DMA at exactly the sample rate, and Mac OS
 * X's audio engine keeps its clock from that (it timestamps each wrap of
 * its DMA ring).  Pull DMA here at the sample rate on the virtual clock; the
 * audio backend drains the ring independently.  Pacing DMA by backend
 * buffer events instead either underran (gaps) or let the guest engine's
 * clock drift so it overwrote audio before it was read (lost samples).
 */
#define SCREAMER_PACE_NS (1 * SCALE_MS)

static void screamer_pace_cb(void *opaque)
{
    ScreamerState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    s->pace_frac += (now - s->pace_last) * (int64_t)s->rate;
    s->pace_last = now;
    int64_t due = s->pace_frac / NANOSECONDS_PER_SECOND;
    s->pace_frac -= due * NANOSECONDS_PER_SECOND;
    due = MIN(due, (int64_t)s->rate / 20);    /* at most 50 ms after a stall */

    /*
     * Arm the next tick before moving data.  Completing a descriptor can
     * start the next one synchronously, and pmac_screamer_tx() takes a timer
     * that is not pending to mean the hardware was idle: it would clear
     * pace_frac and lose the fraction of a frame carried over.
     */
    timer_mod(s->pace_timer, now + SCREAMER_PACE_NS);

    int moved = 0;
    while (due > 0 && s->tx) {
        int n = pmac_screamer_tx_transfer(s, due);
        if (n == 0) {
            if (s->voice) {
                break;                      /* ring full: backend is behind */
            }
            /* No voice to blame: the ring was already full (e.g. left over
             * from before the voice closed) rather than filled by this
             * transfer, so the drain below never got a chance to run. Drain
             * it here too and retry -- there's always room once drained,
             * since the ring exists whenever this runs (qemu#21). */
            s->rpos = s->wpos;
            s->primed = false;
            continue;
        }
        due -= n;
        moved += n;
        if (!s->voice) {
            /* No host output: play to nowhere. Clear primed too, so a voice
             * that reopens later refills its jitter buffer before resuming
             * playback instead of resuming mid-silence with none queued. */
            s->rpos = s->wpos;
            s->primed = false;
        }
    }
    if (moved) {
        s->pace_idle = 0;
    } else if (++s->pace_idle > 200) {      /* ~200 ms without DMA: stop */
        timer_del(s->pace_timer);
    }
}

static void pmac_screamer_tx(DBDMA_io *io)
{
    ScreamerState *s = io->opaque;

    SCREAMER_DPRINTF("DMA TX transfer: addr %" HWADDR_PRIx
                     " len: %x\n", io->addr, io->len);

    s->tx = io;
    s->pace_idle = 0;
    if (!timer_pending(s->pace_timer)) {
        s->pace_last = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        s->pace_frac = 0;
        timer_mod(s->pace_timer, s->pace_last + SCREAMER_PACE_NS);
    }
}

/*
 * The channel is being stopped or flushed.  Let go of the descriptor, so that
 * nothing completes it later; a channel that is still running fetches it
 * again.
 */
static void pmac_screamer_tx_flush(DBDMA_io *io)
{
    ScreamerState *s = io->opaque;

    SCREAMER_DPRINTF("DMA TX flush!\n");
    s->tx = NULL;
    io->processing = false;
}

static void pmac_screamer_rx(DBDMA_io *io)
{
    SCREAMER_DPRINTF("DMA RX transfer: addr %" HWADDR_PRIx
                     " len: %x\n", io->addr, io->len);

    //ScreamerState *s = io->opaque;
    DBDMA_channel *ch = io->channel;
        
    /* FIXME: stop channel after updating with status to stop MacOS 9 freezing */
    ch->regs[DBDMA_STATUS] &= ~RUN;

    io->dma_end(io);
}

static void pmac_screamer_rx_flush(DBDMA_io *io)
{
    DBDMA_channel *ch = io->channel;
    dbdma_cmd *current = &ch->current;
    uint16_t cmd;

    SCREAMER_DPRINTF("DMA RX flush!\n");
#if 1
    cmd = le16_to_cpu(current->command) & COMMAND_MASK;
    if (cmd == INPUT_MORE || cmd == INPUT_LAST) {
        current->xfer_status = cpu_to_le16(ch->regs[DBDMA_STATUS]);
        current->res_count = cpu_to_le16(io->len);

        dma_memory_write(&address_space_memory, ch->regs[DBDMA_CMDPTR_LO],
                         &ch->current, sizeof(dbdma_cmd),
                         MEMTXATTRS_UNSPECIFIED);
    }
#endif
}

void macio_screamer_register_dma(ScreamerState *s, void *dbdma, int txchannel, int rxchannel)
{
    s->tx_io = &((DBDMAState *)dbdma)->channels[txchannel].io;
    DBDMA_register_channel(dbdma, txchannel, s->dma_tx_irq,
                           pmac_screamer_tx, pmac_screamer_tx_flush, s);
    DBDMA_register_channel(dbdma, rxchannel, s->dma_rx_irq,
                           pmac_screamer_rx, pmac_screamer_rx_flush, s);
}

static void screamerspk_callback(void *opaque, int free_b)
{
    ScreamerState *s = opaque;
    int samples, generated;

    if (free_b == 0) {
        return;
    }

    if (s->wpos - s->rpos == 0) {
        if (s->primed) {
            sdbg.underruns++;
        }
        s->primed = false;                  /* underrun: refill first */
        sdbg_tick(s);
        return;
    }
    if (!s->primed) {
        /* a ring smaller than the jitter buffer must still start */
        if (s->wpos - s->rpos < MIN(s->rate * SCREAMER_PRIME_MS / 1000,
                                    s->samples / 2)) {
            return;
        }
        s->primed = true;
    }

    samples = MIN(s->samples, free_b >> s->shift);
    generated = 0;
    while (generated < samples && s->rpos < s->wpos) {
        int at = s->rpos % s->samples;
        int n = MIN(MIN(samples - generated, s->wpos - s->rpos), s->samples - at);
        int w = audio_be_write(s->audio_be, s->voice, s->mixbuf + ((uintptr_t)at << s->shift),
                          n << s->shift) >> s->shift;
        s->rpos += w;
        generated += w;
        if (w < n) {
            break;
        }
    }

    SCREAMER_DPRINTF("  - generated %d, wpos %d, rpos %d\n", generated, s->wpos, s->rpos);
    sdbg.written += generated;
    sdbg_tick(s);

    if (s->rpos >= s->samples) {          /* keep the counters small */
        int base = s->rpos - s->rpos % s->samples;
        s->rpos -= base;
        s->wpos -= base;
    }

}

static void screamer_update_volume(ScreamerState *s);

static void screamer_update_settings(ScreamerState *s)
{
    struct audsettings as = { s->rate, 2, AUDIO_FORMAT_S16,
        1 };

    /*
     * The ring first: the guest's DMA fills it whether or not the host has
     * a voice for it. Without one, the ring stayed unallocated (samples
     * stayed 0) or, once allocated, just filled up and stalled since
     * nothing ever drained it -- either way the guest's DBDMA transfer
     * never completes, which looks like a hang, not silence. See the
     * !s->voice drain in screamer_pace_cb below.
     */
    s->shift = 2;
    if (!s->mixbuf) {
        /* PPCMAC_SCREAMER_RING=<frames> overrides the default (for tuning) */
        const char *e = getenv("PPCMAC_SCREAMER_RING");
        s->samples = e ? MAX(atoi(e), 256) : SCREAMER_RING_FRAMES;
        s->mixbuf = g_malloc0(s->samples << s->shift);
    }

    if (!s->audio_be) {
        return;                             /* silent: see realize */
    }
    s->voice = audio_be_open_out(s->audio_be, s->voice, s_spk, s, screamerspk_callback, &as);
    if (!s->voice) {
        warn_report("screamer: could not open the audio voice");
        return;
    }

    audio_be_set_active_out(s->audio_be, s->voice, true);
    screamer_update_volume(s);      /* a new voice starts at full volume */
}

static void screamer_update_volume(ScreamerState *s)
{
    uint8_t muted = s->codec_ctrl_regs[0x1] & 0x80 ? 1 : 0;
    uint8_t att_left = (s->codec_ctrl_regs[0x4] & 0xf);
    uint8_t att_right = (s->codec_ctrl_regs[0x4] & 0x3c0) >> 6;

    SCREAMER_DPRINTF("setting mute: %d, attenuation L: %d R: %d\n",
                     muted, att_left, att_right);

    if (!s->voice) {
        return;
    }
    audio_be_set_volume_out_lr(s->audio_be, s->voice, muted, (0xf - att_left) << 4,
                       (0xf - att_right) << 4);
}

static void screamer_reset(DeviceState *dev)
{
    ScreamerState *s = SCREAMER(dev);

    if (s->tx) {
        s->tx->processing = false;          /* the channel may be used again */
        s->tx = NULL;
    }
    timer_del(s->pace_timer);
    s->pace_last = s->pace_frac = s->pace_idle = 0;
    s->primed = false;

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->codec_ctrl_regs, 0, sizeof(s->codec_ctrl_regs));

    s->rate = 44100;
    s->wpos = s->rpos = 0;
    screamer_update_settings(s);
}

static int screamer_pre_save(void *opaque)
{
    ScreamerState *s = opaque;

    s->tx_busy = s->tx != NULL;
    return 0;
}

static int screamer_post_load(void *opaque, int version_id)
{
    ScreamerState *s = opaque;

    if (s->rate < 7350 || s->rate > 44100) {
        error_report("screamer: corrupt snapshot: sample rate %u", s->rate);
        return -1;
    }
    /* The descriptor itself came with the DBDMA channel. */
    s->tx = s->tx_busy ? s->tx_io : NULL;
    /* Queued samples were the old host's; play on from here. */
    s->wpos = s->rpos = 0;
    s->primed = false;
    screamer_update_settings(s);
    return 0;
}

static const VMStateDescription vmstate_screamer = {
    .name = "screamer",
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_save = screamer_pre_save,
    .post_load = screamer_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ScreamerState, 6),
        VMSTATE_UINT32_ARRAY(codec_ctrl_regs, ScreamerState, 8),
        VMSTATE_UINT32(rate, ScreamerState),
        VMSTATE_BOOL(tx_busy, ScreamerState),
        VMSTATE_INT64(pace_last, ScreamerState),
        VMSTATE_INT64(pace_frac, ScreamerState),
        VMSTATE_INT64(pace_idle, ScreamerState),
        VMSTATE_TIMER_PTR(pace_timer, ScreamerState),
        VMSTATE_END_OF_LIST()
    }
};

static void screamer_realizefn(DeviceState *dev, Error **errp)
{
    ScreamerState *s = SCREAMER(dev);

    Error *no_audio = NULL;

    /*
     * The sound chip is part of every Mac machine here.  A command line with
     * no audio backend (-nodefaults) must still start: it is merely silent.
     */
    if (!audio_be_check(&s->audio_be, &no_audio)) {
        warn_report("screamer: no sound: %s", error_get_pretty(no_audio));
        error_free(no_audio);
        s->audio_be = NULL;
    }

    s->rate = 44100;
    s->pace_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, screamer_pace_cb, s);
    screamer_update_settings(s);
}

static void screamer_control_write(ScreamerState *s, uint32_t val)
{
    SCREAMER_DPRINTF("%s: val %" PRId32 "\n", __func__, val);
        
    /* Basic rate selection */
    switch ((val & 0x700) >> 8) {
    case 0x00:
        s->rate = 44100;
        break;
    case 0x1:
        s->rate = 29400;
        break;
    case 0x2:
        s->rate = 22050;
        break;
    case 0x3:
        s->rate = 17640;
        break;
    case 0x4:
        s->rate = 14700;
        break;
    case 0x5:
        s->rate = 11025;
        break;
    case 0x6:
        s->rate = 8820;
        break;
    case 0x7:
        s->rate = 7350;
        break;
    }

    SCREAMER_DPRINTF("basic rate: %d\n", s->rate);
    screamer_update_settings(s);
    
    s->regs[0] = val;
}

static void screamer_codec_write(ScreamerState *s, hwaddr addr, uint64_t val)
{
    /* Register 3 is not a register (Apple: kInvalidRegNumber = 3). */
    if (addr == 3 || addr >= ARRAY_SIZE(s->codec_ctrl_regs)) {
        return;
    }

    //SCREAMER_DPRINTF("%s: addr " HWADDR_PRIx " val %" PRIx64 "\n", __func__, addr, val);

    if (addr == 0x1) {
        /* Clear recalibrate if set */
        val = val & ~CODEC_CTRL1_RECALIBRATE;
    }
    s->codec_ctrl_regs[addr] = val;

    if (addr == 0x1 || addr == 0x4) {
        /* mute, speaker attenuation */
        screamer_update_volume(s);
    }
}

static uint64_t screamer_read(void *opaque, hwaddr addr, unsigned size)
{
    ScreamerState *s = opaque;
    uint32_t val;

    addr = addr >> 4;
    sdbg.reads[addr & 15]++;
    switch (addr) {
    case SND_CTRL_REG:
        val = s->regs[addr];
        break;
    case CODEC_CTRL_REG:
        val = s->regs[addr] & ~CODEC_CTRL_MASKECMD;
        break;
    case CODEC_STAT_REG:
        if (s->codec_ctrl_regs[7] & 1) {
            /*
             * Read-back mode.  Register 7 bits 3:1 select one of the eight
             * codec registers.  The value comes back in bits 15:4 of the
             * status register (Apple's drivers shift it down by 4), and the
             * valid bit stays set: the driver waits for it before every
             * codec write, including the one that ends read-back.
             */
            val = s->codec_ctrl_regs[(s->codec_ctrl_regs[7] >> 1) & 0x7];
            val = CODEC_STAT_MASK_VALID | ((val & 0xfff) << 4);
        } else {
            /* Return status register */
            val = CODEC_STAT_MANUFACTURER_CRYSTAL | CODEC_STAT_AWACS_REVISION |
                  CODEC_STAT_MASK_VALID;
        }
        break;
    case CLIP_CNT_REG:
    case BYTE_SWAP_REG:
    case FRAME_CNT_REG:
        val = s->regs[addr];
        break;
    default:
        qemu_log_mask(LOG_UNIMP,
                  "screamer: Unimplemented register read "
                  "reg 0x%" HWADDR_PRIx " size 0x%x\n",
                  addr, size);
        val = 0;
        break;
    }

    SCREAMER_DPRINTF("%s: addr " HWADDR_FMT_plx " -> %x\n", __func__, addr, val);

    return val;
}

static void screamer_write(void *opaque, hwaddr addr,
                           uint64_t val, unsigned size)
{
    ScreamerState *s = opaque;
    uint32_t codec_addr;

    addr = addr >> 4;

    SCREAMER_DPRINTF("%s: addr " HWADDR_FMT_plx " val %" PRIx64 "\n", __func__, addr, val);

    switch (addr) {
    case SND_CTRL_REG:
        screamer_control_write(s, val & 0xffffffff);
        break;
    case CODEC_CTRL_REG:
        s->regs[addr] = val & 0xffffffff;
        codec_addr = (val & 0x7fff) >> 12;
        screamer_codec_write(s, codec_addr, val & 0xfff);
        break;
    case CODEC_STAT_REG:
        /* Status is read-only */
        break;
    case CLIP_CNT_REG:
    case BYTE_SWAP_REG:
        s->regs[addr] = val & 0xffffffff;
        break;
    default:
        qemu_log_mask(LOG_UNIMP,
                  "screamer: Unimplemented register write "
                  "reg 0x%" HWADDR_PRIx " size 0x%x value 0x%" PRIx64 "\n",
                  addr, size, val);
        break;
    }

    return;
}

static const MemoryRegionOps screamer_ops = {
    .read = screamer_read,
    .write = screamer_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    }
};

static void screamer_initfn(Object *obj)
{
    SysBusDevice *d = SYS_BUS_DEVICE(obj);
    ScreamerState *s = SCREAMER(obj);

    memory_region_init_io(&s->mem, obj, &screamer_ops, s, "screamer", 0x1000);
    sysbus_init_mmio(d, &s->mem);
    sysbus_init_irq(d, &s->irq);
    sysbus_init_irq(d, &s->dma_tx_irq);
    sysbus_init_irq(d, &s->dma_rx_irq);
}

static const Property screamer_properties[] = {
    DEFINE_AUDIO_PROPERTIES(ScreamerState, audio_be),
};

static void screamer_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = screamer_realizefn;
    device_class_set_legacy_reset(dc, screamer_reset);
    dc->vmsd = &vmstate_screamer;
    device_class_set_props(dc, screamer_properties);
}

static const TypeInfo screamer_type_info = {
    .name = TYPE_SCREAMER,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ScreamerState),
    .instance_init = screamer_initfn,
    .class_init = screamer_class_init,
};

static void screamer_register_types(void)
{
    type_register_static(&screamer_type_info);
}

type_init(screamer_register_types)
