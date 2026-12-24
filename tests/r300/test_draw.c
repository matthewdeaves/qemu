/* Assemble the first Quartz Extreme draw captured from Tiger. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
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
    printf("Quartz Extreme quad: PASS\n");
    r300_draw_free(&p);
    return 0;
}
