/*
 * qemu#20 regression: CNTL_BITBLT_MULTI and CNTL_PAINT_MULTI must never read
 * past their own declared body_dw, however the GMC flags are set.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "../../hw/display/r200_2d.h"

/*
 * A buffer that ends at a page with no access: a read of d[body_dw] or
 * beyond stops the program.
 */
static uint32_t *mkbuf(uint32_t body_dw, ...)
{
    size_t page = 65536;    /* a whole number of pages on any host */
    char *m = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint32_t *d;
    va_list ap;

    assert(m != MAP_FAILED && !mprotect(m + page, page, PROT_NONE));
    d = (uint32_t *)(m + page) - body_dw;
    va_start(ap, body_dw);
    for (uint32_t i = 0; i < body_dw; i++) {
        d[i] = va_arg(ap, uint32_t);
    }
    va_end(ap);
    return d;
}

static void check_bbm_minimal(void)
{
    /* No GMC bits set: 1-dword header, both PO from the default register. */
    uint32_t *d = mkbuf(4, 0x00000000u, 11, 22, 33);
    uint32_t hdr_dw, src_po, dst_po, clip_tl, clip_br;
    bool ok = ppc_mac_gpu_bbm_header(d, 4, 0xAAAAAAAAu, &hdr_dw, &src_po,
                                      &dst_po, &clip_tl, &clip_br);
    assert(ok && hdr_dw == 1);
    assert(src_po == 0xAAAAAAAAu && dst_po == 0xAAAAAAAAu);
    puts("bbm minimal header: PASS");
}

static void check_bbm_full_header_fits(void)
{
    /*
     * All four header-growing GMC bits set, body_dw exactly 6: the 6-dword
     * header (GMC, src_po, dst_po, [src clip skipped], clip_tl, clip_br)
     * fits exactly -- must succeed and read the real values.
     */
    uint32_t gmc = R200_GMC_SRC_PITCH_OFFSET_CNTL |
                   R200_GMC_DST_PITCH_OFFSET_CNTL
                 | R200_GMC_SRC_CLIPPING | R200_GMC_DST_CLIPPING;
    uint32_t *d = mkbuf(6, gmc, 0x11111111u, 0x22222222u, 0xdeadbeefu,
                         0x33333333u, 0x44444444u);
    uint32_t hdr_dw, src_po, dst_po, clip_tl, clip_br;
    bool ok = ppc_mac_gpu_bbm_header(d, 6, 0, &hdr_dw, &src_po, &dst_po,
                                      &clip_tl, &clip_br);
    assert(ok && hdr_dw == 6);
    assert(src_po == 0x11111111u && dst_po == 0x22222222u);
    assert(clip_tl == 0x33333333u && clip_br == 0x44444444u);
    puts("bbm full header, body_dw exactly enough: PASS");
}

/*
 * qemu#20's own overrun shape: all four GMC bits set (implying a 6-dword
 * header) but body_dw only 4 -- the guard that dispatches BITBLT_MULTI at
 * all is body_dw >= 4, so this is the smallest packet the real code path
 * can reach here with. Before the fix this read d[4]/d[5], 2 dwords past
 * a 4-dword allocation.
 */
static void check_bbm_overrun_rejected(void)
{
    uint32_t gmc = R200_GMC_SRC_PITCH_OFFSET_CNTL |
                   R200_GMC_DST_PITCH_OFFSET_CNTL
                 | R200_GMC_SRC_CLIPPING | R200_GMC_DST_CLIPPING;
    uint32_t *d = mkbuf(4, gmc, 1, 2, 3);
    uint32_t hdr_dw, src_po, dst_po, clip_tl, clip_br;
    bool ok = ppc_mac_gpu_bbm_header(d, 4, 0, &hdr_dw, &src_po, &dst_po,
                                      &clip_tl, &clip_br);
    assert(!ok);

    /* body_dw = 5: still one short (needs 6). */
    d = mkbuf(5, gmc, 1, 2, 3, 4);
    ok = ppc_mac_gpu_bbm_header(d, 5, 0, &hdr_dw, &src_po, &dst_po,
                                 &clip_tl, &clip_br);
    assert(!ok);
    puts("bbm overrun (body_dw 4 and 5, all GMC bits set): PASS "
         "(rejected, no OOB read)");
}

static void check_pm_minimal(void)
{
    /* No PO, no clipping, no solid brush: 1-dword header. */
    uint32_t *d = mkbuf(3, 0x00000000u, 100, 200);
    uint32_t idx, offset, pitch, po, x0, y0, x1, y1, color;
    bool ok = ppc_mac_gpu_pm_header(d, 3, 0x55555555u, 0x66666666u, &idx,
                                     &offset, &pitch, &po, &x0, &y0, &x1, &y1,
                                     &color);
    assert(ok && idx == 1 && color == 0x66666666u);
    puts("pm minimal header: PASS");
}

/*
 * qemu#20's own overrun shape: has_po + SRC_CLIPPING push idx to 3 before
 * the brush-colour read, but body_dw (the dispatch guard's minimum) is
 * only 3 -- before the fix this read d[3], 1 dword past a 3-dword
 * allocation, and idx (4) then exceeded body_dw (3), which underflows
 * (body_dw - idx) in the caller's fill-count arithmetic.
 */
static void check_pm_overrun_rejected(void)
{
    uint32_t gmc = R200_GMC_DST_PITCH_OFFSET_CNTL | R200_GMC_SRC_CLIPPING
                 | (0xD << 4);   /* has_po=1, brush=solid */
    uint32_t *d = mkbuf(3, gmc, 0xAAAAAAAAu, 0xBBBBBBBBu);
    uint32_t idx, offset, pitch, po, x0, y0, x1, y1, color;
    bool ok = ppc_mac_gpu_pm_header(d, 3, 0, 0, &idx, &offset, &pitch, &po,
                                     &x0, &y0, &x1, &y1, &color);
    assert(!ok);

    /*
     * body_dw = 4: exactly enough (GMC, po, [src clip skip], color). d[2]
     * is the skipped SRC_SC_BOTTOM_RIGHT dword -- consumed positionally
     * but never read, so the colour is d[3], not d[2].
     */
    d = mkbuf(4, gmc, 0xAAAAAAAAu, 0xCCCCCCCCu, 0xdeadbeefu);
    ok = ppc_mac_gpu_pm_header(d, 4, 0, 0, &idx, &offset, &pitch, &po,
                                &x0, &y0, &x1, &y1, &color);
    assert(ok && idx == 4 && color == 0xdeadbeefu);
    puts("pm overrun (has_po + src_clip + solid brush, body_dw 3 vs 4): PASS");
}

/*
 * Codex --high review (qemu#20): DST_CLIPPING used to silently skip the
 * clip read and still succeed when body_dw was too short for it, instead
 * of rejecting the packet like every other short-header case here. Never
 * an OOB read (the read itself was already gated), just an inconsistent
 * "malformed packet accepted with defaults" outcome.
 */
static void check_pm_dst_clipping_too_short_rejected(void)
{
    uint32_t gmc = R200_GMC_DST_CLIPPING | (
        0xD << 4);   /* no PO, solid brush */
    /*
     * idx=1 after header; DST_CLIPPING needs d[1],d[2] (idx+2<=body_dw), so
     * body_dw=2 is one short.
     */
    uint32_t *d = mkbuf(2, gmc, 0xdeadbeefu);
    uint32_t idx, offset, pitch, po, x0, y0, x1, y1, color;
    bool ok = ppc_mac_gpu_pm_header(d, 2, 0, 0, &idx, &offset, &pitch, &po,
                                     &x0, &y0, &x1, &y1, &color);
    assert(!ok);

    /* body_dw=4: exactly enough (GMC, clip_tl, clip_br, color). */
    d = mkbuf(4, gmc, 0x00010002u, 0x00030004u, 0x77777777u);
    ok = ppc_mac_gpu_pm_header(d, 4, 0, 0, &idx, &offset, &pitch, &po,
                                &x0, &y0, &x1, &y1, &color);
    assert(ok && idx == 4 && color == 0x77777777u);
    assert(x0 == 2 && y0 == 1 && x1 == 4 && y1 == 3);
    puts("pm DST_CLIPPING too-short header rejected "
         "(not silently skipped): PASS");
}

/*
 * Every combination of the bits that move the header, at every length, with
 * words whose every field differs: the words are taken in order, the source
 * clip word is passed over, and a missing word refuses the packet.
 */
static uint32_t rnd(void)
{
    static uint32_t x = 2463534242u;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static uint32_t *copybuf(const uint32_t *w, uint32_t n)
{
    static char *m;
    size_t page = 65536;

    if (!m) {
        m = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(m != MAP_FAILED && !mprotect(m + page, page, PROT_NONE));
    }
    return memcpy(m + page - 4 * n, w, 4 * n);
}

static void check_every_header(void)
{
    for (unsigned n = 0; n < 64 * 8 * 20; n++) {
        unsigned bits = n % 64, len = 1 + n / 64 % 8;
        uint32_t w[8], def_po = rnd(), def_color = rnd();

        for (unsigned i = 0; i < 8; i++) {
            w[i] = rnd();
        }
        /* bits: source and destination PO, source and destination clip */
        w[0] = (w[0] & ~0xFFu) | (bits & 15) | (bits >> 4 & 1 ? 0xD0 : 0x20);

        const uint32_t *d = copybuf(w, len);
        uint32_t at = 1, src = def_po, dst = def_po, tl = 0, br = 0x3FFF3FFF;
        uint32_t hdr, sp, dp, ctl, cbr;
        bool fits = true;

        if (bits & 1) {
            fits = at < len;
            src = fits ? w[at++] : src;
        }
        if (bits & 2 && fits) {
            fits = at < len;
            dst = fits ? w[at++] : dst;
        }
        at += bits >> 2 & 1;
        if (bits & 8 && fits) {
            fits = at + 2 <= len;
            if (fits) {
                tl = w[at++];
                br = w[at++];
            }
        }
        assert(ppc_mac_gpu_bbm_header(d, len, def_po, &hdr, &sp, &dp,
                                      &ctl, &cbr) == fits);
        if (fits) {
            assert(hdr == at && sp == src && dp == dst);
            assert(ctl == tl && cbr == br);
        }

        /* the paint packet has one PO only, and may bring its colour */
        uint32_t po = def_po, color = def_color, idx, off, pitch, pov;
        uint32_t x0, y0, x1, y1, c, ex0 = 0, ey0 = 0, ex1 = 0x3FFF;
        uint32_t ey1 = 0x3FFF;

        at = 1;
        fits = true;
        if (bits & 2) {
            fits = at < len;
            po = fits ? w[at++] : po;
        }
        at += bits >> 2 & 1;
        if (bits & 8 && fits) {
            fits = at + 2 <= len;
            if (fits) {
                ex0 = w[at] & 0x3FFF;
                ey0 = w[at] >> 16 & 0x3FFF;
                ex1 = w[at + 1] & 0x3FFF;
                ey1 = w[at + 1] >> 16 & 0x3FFF;
                at += 2;
            }
        }
        if (bits & 16 && fits) {
            fits = at < len;
            color = fits ? w[at++] : color;
        }
        assert(ppc_mac_gpu_pm_header(d, len, def_po, def_color, &idx, &off,
                                     &pitch, &pov, &x0, &y0, &x1, &y1,
                                     &c) == fits);
        if (fits) {
            /* offset in KiB in bits 0-21, pitch in 64 bytes in 22-29 */
            assert(idx == at && c == color);
            assert(off == (po & 0x3FFFFF) * 1024u);
            assert(pitch == (po >> 22 & 0xFF) * 64u);
            assert(pov == (bits & 2 ? po : 0));
            assert(x0 == ex0 && y0 == ey0 && x1 == ex1 && y1 == ey1);
        }
    }
    puts("every header, bit and length: PASS");
}

int main(void)
{
    check_every_header();
    check_bbm_minimal();
    check_bbm_full_header_fits();
    check_bbm_overrun_rejected();
    check_pm_minimal();
    check_pm_overrun_rejected();
    check_pm_dst_clipping_too_short_rejected();
    return 0;
}
