/*
 * The headers of the CP's 2D packets, as plain C so that
 * tests/r300/test_2d_packet_headers.c can run them on their own.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_DISPLAY_R200_2D_H
#define HW_DISPLAY_R200_2D_H

#include <stdbool.h>
#include <stdint.h>

/* DP_GUI_MASTER_CNTL bits that lengthen a packet's header */
#define R200_GMC_SRC_PITCH_OFFSET_CNTL (1 << 0)
#define R200_GMC_DST_PITCH_OFFSET_CNTL (1 << 1)
#define R200_GMC_SRC_CLIPPING          (1 << 2)
#define R200_GMC_DST_CLIPPING          (1 << 3)

/*
 * CNTL_BITBLT_MULTI: the header is 1 to 6 dwords depending on which GMC
 * bits are set, but body_dw is the packet's own declared length, and a
 * guest may set bits for 6 dwords while declaring 4.  Each conditional
 * dword is read only if its index is below body_dw.  Pure (no I/O, no
 * device state), tested by tests/r300/test_2d_packet_headers.c.
 *
 * Precondition: body_dw >= 1 (d[0], the GMC word, is read unconditionally).
 * The only caller enforces this via its own body_dw >= 4 dispatch guard.
 */
static inline bool ppc_mac_gpu_bbm_header(const uint32_t *d, uint32_t body_dw,
                                          uint32_t default_po,
                                          uint32_t *hdr_dw_out,
                                          uint32_t *src_po_out,
                                          uint32_t *dst_po_out,
                                          uint32_t *clip_tl_out,
                                          uint32_t *clip_br_out)
{
    uint32_t gmc = d[0];
    uint32_t hdr_dw = 1;   /* d[0] = GMC */
    uint32_t src_po = default_po, dst_po = default_po;
    uint32_t clip_tl = 0, clip_br = 0x3FFF3FFF;

    if (gmc & R200_GMC_SRC_PITCH_OFFSET_CNTL) {
        if (hdr_dw >= body_dw) {
            return false;
        }
        src_po = d[hdr_dw++];
    }
    if (gmc & R200_GMC_DST_PITCH_OFFSET_CNTL) {
        if (hdr_dw >= body_dw) {
            return false;
        }
        dst_po = d[hdr_dw++];
    }
    if (gmc & R200_GMC_SRC_CLIPPING) {
        hdr_dw++;                   /* SRC_SC_BOTTOM_RIGHT, not read */
    }
    if (gmc & R200_GMC_DST_CLIPPING) {
        if (hdr_dw + 2 > body_dw) {
            return false;
        }
        clip_tl = d[hdr_dw++];
        clip_br = d[hdr_dw++];
    }

    *hdr_dw_out = hdr_dw;
    *src_po_out = src_po;
    *dst_po_out = dst_po;
    *clip_tl_out = clip_tl;
    *clip_br_out = clip_br;
    return true;
}

/*
 * CNTL_PAINT_MULTI: as BITBLT_MULTI above, each conditional dword is read
 * only if body_dw holds it, so idx never passes body_dw and the caller's
 * (body_dw - idx) / 2 cannot underflow.
 *
 * Precondition: body_dw >= 1; the only caller requires 3. The source-clip
 * word (GMC bit 2) is skipped, not read.
 */
static inline bool ppc_mac_gpu_pm_header(const uint32_t *d, uint32_t body_dw,
                                         uint32_t default_po,
                                         uint32_t default_color,
                                         uint32_t *idx_out,
                                         uint32_t *offset_out,
                                         uint32_t *pitch_out, uint32_t *po_out,
                                         uint32_t *clip_x0_out,
                                         uint32_t *clip_y0_out,
                                         uint32_t *clip_x1_out,
                                         uint32_t *clip_y1_out,
                                         uint32_t *color_out)
{
    uint32_t gmc = d[0];
    bool has_po = (gmc >> 1) & 1;
    uint32_t idx = 1;
    uint32_t po, offset, pitch;

    if (has_po) {
        if (idx >= body_dw) {
            return false;
        }
        po = d[idx++];
    } else {
        po = default_po;
    }
    offset = (po & 0x3FFFFF) << 10;
    pitch  = (po & 0x3FC00000) >> 16;

    uint32_t clip_x0 = 0, clip_y0 = 0, clip_x1 = 0x3FFF, clip_y1 = 0x3FFF;
    if (gmc & R200_GMC_SRC_CLIPPING) {
        idx++;                      /* SRC_SC_BOTTOM_RIGHT, not read */
    }
    if (gmc & R200_GMC_DST_CLIPPING) {
        if (idx + 2 > body_dw) {
            return false;
        }
        uint32_t tl = d[idx++], br = d[idx++];
        clip_x0 = tl & 0x3FFF;
        clip_y0 = (tl >> 16) & 0x3FFF;
        clip_x1 = br & 0x3FFF;          /* exclusive */
        clip_y1 = (br >> 16) & 0x3FFF;
    }

    uint32_t brush_type = (gmc >> 4) & 0xF;
    uint32_t color;
    if (brush_type == 0xD) {
        if (idx >= body_dw) {
            return false;
        }
        color = d[idx++];
    } else {
        color = default_color;
    }

    *idx_out = idx;
    *offset_out = offset;
    *pitch_out = pitch;
    *po_out = has_po ? po : 0;
    *clip_x0_out = clip_x0;
    *clip_y0_out = clip_y0;
    *clip_x1_out = clip_x1;
    *clip_y1_out = clip_y1;
    *color_out = color;
    return true;
}

#endif
