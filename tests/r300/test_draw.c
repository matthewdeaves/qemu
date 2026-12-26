/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Assemble the first Quartz Extreme draw captured from Tiger. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../hw/display/r300/r300_draw.h"

static bool no_read(void *o, uint32_t a, void *d, uint32_t l) { return false; }

/*
 * Counts and lengths come from the guest.  Each buffer here is longer than
 * the length given, so that a read past it shows as a wrong value.
 */
static void short_packets(void)
{
    /* Two arrays: formats in d[1], addresses in d[2] and d[3]. */
    const uint32_t ptr[6] = { 2, 0x04040404, 0x100, 0x200, 0x300, 0x400 };
    const uint32_t dw[4] = { 0x00020001, 0x00040003, 0xBAD0BAD0, 0xBAD0BAD0 };
    R300Arrays arr;

    r300_load_vbpntr(&arr, ptr, 0);
    assert(arr.count == 0);
    r300_load_vbpntr(&arr, ptr, 2);
    assert(arr.count == 0);
    r300_load_vbpntr(&arr, ptr, 3);
    assert(arr.count == 1 && arr.a[0].addr == 0x100 && arr.a[1].addr == 0);
    r300_load_vbpntr(&arr, ptr, 4);
    assert(arr.count == 2 && arr.a[1].addr == 0x200);

    assert(r300_index_at(dw, 2, true, 1) == 0x00040003);
    assert(r300_index_at(dw, 2, true, 2) == 0);
    assert(r300_index_at(dw, 2, false, 3) == 4);
    assert(r300_index_at(dw, 2, false, 4) == 0);

    assert(r300_msaa_offset(0, 0, 2, 64, 4, 1) != ~0u);
    assert(r300_msaa_offset(0, 0, 2, 64, 4, 2) == ~0u);
    assert(r300_msaa_offset(0, 0, 4, 64, 4, 4) == ~0u);
    assert(r300_msaa_offset(0, 0, 3, 64, 4, 0) == ~0u);
}

/*
 * The same draw shaded on the GPU: the shader text must name only the four
 * colours and only scalars the vertex has.
 */
static void shader_names(R300State *st, const uint32_t *pkt3)
{
    R300Arrays arr = { 0 };
    R300DrawPacket p;
    const char *err;

    st->gpu_vs = true;
    assert(r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err));
    assert(p.vs_msl && !strstr(p.vs_msl, "col4") && !strstr(p.vs_msl, "o-1") &&
           !strstr(p.vs_msl, "o255"));
    r300_draw_free(&p);
    st->gpu_vs = false;
}

/*
 * The shader text for the draw, for the caller to look into; NULL when the
 * vertex program is left to the CPU.
 */
static char *shader(R300State *st, const uint32_t *pkt3)
{
    R300Arrays arr = { 0 };
    R300DrawPacket p;
    const char *err;
    char *msl;

    st->gpu_vs = true;
    assert(r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err));
    msl = p.vs_msl ? strdup(p.vs_msl) : NULL;
    r300_draw_free(&p);
    st->gpu_vs = false;
    return msl;
}

/*
 * RS_IP selectors and vertex layouts the guest can ask for beyond what a
 * vertex has: they give zero, and nothing past an array is touched.
 */
static void selectors(R300State *st, const uint32_t *pkt3)
{
    R300Arrays arr = { 0 };
    R300DrawPacket p;
    const char *err;
    uint32_t fmt1 = r300_reg(st, 0x2094), nscal = 0;

    for (int t = 0; t < 8; t++) {
        nscal += (fmt1 >> (3 * t)) & 7;
    }
    assert(nscal && nscal < 63);
    /*
     * Texture pointer at the first scalar that is not there, every component
     * taking pointer + 0; colour pointer 4, format RGBA.
     */
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x4310 + 4 * i, nscal | (4u << 6));
    }
    shader_names(st, pkt3);
    assert(r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err));
    for (unsigned i = 0; i < p.num_verts; i++) {
        for (int c = 0; c < 4; c++) {
            assert(p.verts[i].v[0][c] == 0 && p.verts[i].v[1][c] == 0);
        }
    }
    r300_draw_free(&p);
    /* Component selector 4 is the constant zero, not a fifth scalar. */
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x4310 + 4 * i, (04444u << 13) | (4u << 6));
    }
    shader_names(st, pkt3);
    assert(r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err));
    for (unsigned i = 0; i < p.num_verts; i++) {
        for (int c = 0; c < 4; c++) {
            assert(p.verts[i].v[0][c] == 0 && p.verts[i].v[1][c] == 0);
        }
    }
    r300_draw_free(&p);
    /*
     * A point sprite gives (s, t) past the vertex's scalars, then 0 and 1:
     * the third of them is not a third coordinate.
     */
    uint32_t points[49];
    memcpy(points, pkt3, sizeof(points));
    points[0] = 0x00040031;
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x4310 + 4 * i, nscal | (03210u << 13));
    }
    assert(r300_draw_build(st, &arr, 0x35, points, 49, no_read, NULL, &p, &err));
    assert(p.num_verts && p.verts[0].v[0][2] == 0 && p.verts[0].v[0][3] == 1);
    r300_draw_free(&p);
    assert(nscal >= 3);
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x4310 + 4 * i, (nscal - 3) | (04444u << 13));
    }
    assert(r300_draw_build(st, &arr, 0x35, points, 49, no_read, NULL, &p, &err));
    for (unsigned i = 0; i < p.num_verts; i++) {
        for (int c = 0; c < 4; c++) {
            assert(p.verts[i].v[0][c] == 0);
        }
    }
    r300_draw_free(&p);
    /* Fog from W (GB_SELECT 4) is not a fifth colour. */
    r300_state_write(st, 0x4BC0, 1);
    r300_state_write(st, 0x401C, 4);
    shader_names(st, pkt3);
    assert(r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err));
    r300_draw_free(&p);
    /* PSC swizzle 4, likewise, for every input. */
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x21E0 + 4 * i, 0xF924F924);
    }
    assert(r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err));
    r300_draw_free(&p);
    /* Eight sets of seven scalars: only the 32 there is room for. */
    r300_state_write(st, 0x2094, 0xFFFFFF);
    if (r300_draw_build(st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err)) {
        r300_draw_free(&p);
    }
    /*
     * Component selector 4 is the constant zero even where a fifth scalar
     * exists, in the shader text too.  A varying the rasterizer does not
     * route is all zero.
     */
    char *msl;
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x4310 + 4 * i, 04444u << 13);
    }
    msl = shader(st, pkt3);
    assert(msl && strstr(msl, "o.v0 = float4(0.0f, 0.0f, 0.0f, 0.0f)") &&
           strstr(msl, "o.v7 = float4(0.0f);"));
    free(msl);
    /* As a colour, format RGBA from colour 0: its first channel is read. */
    for (int i = 0; i < 8; i++) {
        r300_state_write(st, 0x4310 + 4 * i, 0);
    }
    r300_state_write(st, 0x4304, 0);
    r300_state_write(st, 0x4330, 1u << 14);
    msl = shader(st, pkt3);
    assert(msl && strstr(msl, "col0.x") && strstr(msl, "o.v1 = float4(0.0f);"));
    free(msl);
    /*
     * The vertex program's last instruction: the same as the first is a
     * program of one; one past the program store is none.
     */
    r300_state_write(st, 0x22D0, 0);
    msl = shader(st, pkt3);
    assert(msl);
    free(msl);
    r300_state_write(st, 0x22D0, 256u << 20);
    msl = shader(st, pkt3);
    assert(!msl);
}

int main(void)
{
    static R300State st;
    FILE *f = fopen("qe_draw1_full.txt", "r");
    char line[256];
    int mode = 0;

    short_packets();
    assert(f);
    r300_state_reset(&st);
    while (fgets(line, sizeof(line), f)) {
        unsigned a, v, i, d[4];
        float c[4];
        if (strstr(line, "PVS code")) { mode = 1; continue; }
        if (strstr(line, "PVS constants")) { mode = 2; continue; }
        if (mode == 0 && sscanf(line, " %x %x", &a, &v) == 2) r300_state_write(&st, a, v);
        if (mode == 1 && sscanf(line, " %u: %x %x %x %x", &i, &d[0], &d[1], &d[2], &d[3]) == 5)
            memcpy(&st.pvs_mem[i * 4], d, 16);
        if (mode == 2 && sscanf(line, " c%u %f %f %f %f", &i, &c[0], &c[1], &c[2], &c[3]) == 5)
            memcpy(&st.pvs_mem[(512 + i) * 4], c, 16);
    }
    /* First draw: VF_CNTL + 4 vertices x 12 dwords (pos, colour, texcoord). */
    uint32_t pkt3[49] = { 0x0004003D };
    float verts[4][12] = {
        { 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 1 },
        { 256, 0, 0, 1, 1, 1, 1, 1, 256, 0, 0, 1 },
        { 256, 256, 0, 1, 1, 1, 1, 1, 256, 256, 0, 1 },
        { 0, 256, 0, 1, 1, 1, 1, 1, 0, 256, 0, 1 },
    };
    memcpy(&pkt3[1], verts, sizeof(verts));
    R300Arrays arr = { 0 };
    R300DrawPacket p;
    const char *err;
    bool ok = r300_draw_build(&st, &arr, 0x35, pkt3, 49, no_read, NULL, &p, &err);
    if (!ok) { printf("build failed: %s\n", err); return 1; }
    /* The values of the captured draw: an 800x600 window of an 832 pitch
     * target, the quad as two triangles, one 256x256 texture. */
    assert(p.rt_gpu_addr == 0x001ee000 && p.rt_pitch == 832);
    assert(p.rt_width == 832 && p.rt_height == 600 && p.rt_format == 6);
    assert(p.scissor[0] == 0 && p.scissor[1] == 0);
    assert(p.scissor[2] == 800 && p.scissor[3] == 600);
    assert(p.warn == 0 && p.num_verts == 6 && p.prim_class == 0);
    static const float corner[4][2] = {
        { 0, 0 }, { 256, 0 }, { 256, 256 }, { 0, 256 },
    };
    static const float colour[4][4] = {
        { 0, 0, 0, 1 }, { 1, 0, 0, 1 }, { 1, 1, 0, 1 }, { 0, 1, 0, 1 },
    };
    static const int order[6] = { 0, 1, 2, 0, 2, 3 };
    for (unsigned i = 0; i < p.num_verts; i++) {
        R300Vertex *v = &p.verts[i];
        float wx = (v->pos[0] / v->pos[3] + 1) * p.rt_width / 2;
        float wy = (1 - v->pos[1] / v->pos[3]) * p.rt_height / 2;
        assert(fabsf(wx - corner[order[i]][0]) < 0.01f);
        assert(fabsf(wy - corner[order[i]][1]) < 0.01f);
        for (int c = 0; c < 4; c++) {
            assert(v->v[0][c] == colour[order[i]][c]);
            assert(v->v[1][c] == 1.0f);
        }
    }
    assert(p.tex[0].bound && p.tex[0].gpu_addr == 0x003dc000);
    assert(p.tex[0].width == 256 && p.tex[0].height == 256);
    assert(p.tex[0].pitch_bytes == 1024);
    static const unsigned swz[4] = { 2, 1, 0, 5 }, out_sel[4] = { 3, 2, 1, 0 };
    for (int c = 0; c < 4; c++) {
        assert(p.uniforms.tex_swz[0][c] == swz[c]);
        assert(p.uniforms.out_sel[c] == out_sel[c]);
    }
    assert(p.uniforms.tex_info[0][1] == 1 && p.uniforms.rt_swap32 == 1);
    selectors(&st, pkt3);
    printf("Quartz Extreme quad: PASS\n");
    r300_draw_free(&p);
    return 0;
}
