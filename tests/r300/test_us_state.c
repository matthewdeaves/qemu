/*
 * The fragment translator against the registers it reads: what each field
 * of the texture, node, output and colour buffer registers has to put
 * into the MSL, and that the translation cache never hands out the
 * program of other registers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../hw/display/r300/r300_us.h"

#define US_CONFIG           0x4600
#define US_CODE_OFFSET      0x4608
#define US_CODE_ADDR_0      0x4610
#define US_TEX_INST_0       0x4620
#define US_OUT_FMT_0        0x46A4
#define US_ALU_RGB_ADDR_0   0x46C0
#define US_ALU_ALPHA_ADDR_0 0x47C0
#define US_ALU_RGB_INST_0   0x48C0
#define US_ALU_ALPHA_INST_0 0x49C0
#define TX_ENABLE           0x4104
#define TX_FILTER0_0        0x4400
#define TX_FORMAT1_0        0x44C0
#define TX_OFFSET_0         0x4540
#define RB3D_CCTL           0x4E00
#define RB3D_COLORPITCH0    0x4E38
#define VAP_CLIP_CNTL       0x221C

static R300State st;
static R300FSDesc desc;

static void wr(uint32_t reg, uint32_t val)
{
    r300_state_write(&st, reg, val);
}

static void reset(void)
{
    r300_state_reset(&st);
    memset(desc.route, -1, sizeof(desc.route));
}

/* US_CODE_ADDR: ALU start and count, TEX start and count */
static uint32_t node(unsigned as, unsigned an, unsigned ts, unsigned tn)
{
    return as | (an - 1) << 6 | ts << 12 | (tn - 1) << 17;
}

static uint32_t tex_inst(unsigned op, unsigned unit, unsigned src, unsigned dst)
{
    return src | dst << 6 | unit << 11 | op << 15;
}

static char *msl(void)
{
    const char *err;
    char *s = r300_us_to_msl(&st, &desc, &err);

    assert(s && !err);
    return s;
}

static void has(const char *s, const char *want, int line)
{
    if (!strstr(s, want)) {
        fprintf(stderr, "line %d: the program lacks \"%s\"\n", line, want);
        abort();
    }
}
#define HAS(s, w) has(s, w, __LINE__)
#define HASNT(s, w) assert(!strstr(s, w))

/* One node with one texture instruction. */
static char *one_tex(uint32_t inst)
{
    wr(US_CONFIG, 1u << 3);
    wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
    wr(US_TEX_INST_0, inst);
    return msl();
}

static void textures(void)
{
    static const unsigned raw_fmt[] = { 0x02, 0x17, 0x18, 0x1C, 0x1D, 0x1E };
    static const unsigned raw_bpp[] = { 1, 4, 2, 8, 16, 0 };
    static const char *const bias[] = { [1] = "false, 0.0", [3] = "true, 0.0",
                                        [4] = "false, t[21].w" };
    char want[256];

    for (unsigned u = 0; u < 16; u++) {
        for (unsigned op = 1; op <= 4; op++) {
            if (op == 2) {
                continue;
            }
            reset();
            wr(TX_ENABLE, 1u << u);
            wr(TX_FORMAT1_0 + 4 * u, 0x0A);
            char *s = one_tex(tex_inst(op, u, 21, 26));
            snprintf(want, sizeof(want),
                     "    t[26] = r300_tex(tex%u, smp%u, u, %u, t[21], %s, 0u);\n",
                     u, u, u, bias[op]);
            HAS(s, want);
            snprintf(want, sizeof(want),
                     "texture2d<float> tex%u [[texture(%u)]]", u, u);
            HAS(s, want);
            free(s);
        }

        /*
         * Raw formats are fetched as words: format, bytes, endian swap,
         * wraps and filters (not for the float formats), signedness.
         */
        for (unsigned i = 0; i < 6; i++) {
            unsigned fmt = raw_fmt[i];
            bool isfloat = fmt >= 0x18 && fmt <= 0x1D;

            for (unsigned f = 0; f < 4; f++) {
                unsigned wrap_s = 5, wrap_t = 2, wrap_r = 3;
                unsigned mag = f & 1 ? 2 : 1, min = f & 2 ? 2 : 1;
                unsigned sign = f & 1, swap = f;
                unsigned filt = wrap_s << 4 | wrap_t << 8 | wrap_r << 12 |
                                (isfloat ? 0 : f);

                if (!raw_bpp[i]) {
                    continue;
                }
                reset();
                wr(TX_ENABLE, 1u << u);
                wr(TX_FORMAT1_0 + 4 * u, fmt | sign << 22);
                wr(TX_FILTER0_0 + 4 * u, wrap_s | wrap_t << 3 | wrap_r << 6 |
                   mag << 9 | min << 11);
                wr(TX_OFFSET_0 + 4 * u, 0x12340 | swap);
                char *s = one_tex(tex_inst(1, u, 3, 7));
                snprintf(want, sizeof(want),
                         "    t[7] = r300_texu(tex%u, u, %u, t[3], false, 0.0, "
                         "0x%xu, %uu, %uu, 0x%xu, %s);\n", u, u, fmt,
                         raw_bpp[i], swap, filt, sign ? "true" : "false");
                HAS(s, want);
                snprintf(want, sizeof(want),
                         "texture2d<uint> tex%u [[texture(%u)]]", u, u);
                HAS(s, want);
                free(s);
            }
        }

        /* a unit that is off is neither raw nor 3D, whatever its format */
        reset();
        wr(TX_ENABLE, 0xFFFF & ~(1u << u));
        wr(TX_FORMAT1_0 + 4 * u, 0x1C | 1u << 25);
        char *s = one_tex(tex_inst(1, u, 0, 0));
        HASNT(s, "= r300_texu(tex");
        snprintf(want, sizeof(want), "texture2d<float> tex%u [[", u);
        HAS(s, want);
        free(s);
    }

    /* coordinate type and border: TX_FILTER0 wraps 6 and 7 */
    for (unsigned dim = 0; dim < 4; dim++) {
        static const char *const dims[] = { "texture2d", "texture3d",
                                            "texturecube", "texture2d" };
        for (unsigned v = 0; v < 8 * 8 * 8 * 4; v++) {
            unsigned w[3] = { v & 7, v >> 3 & 7, v >> 6 & 7 };
            unsigned mag = v >> 9 & 1 ? 2 : 1, min = v >> 10 & 1 ? 2 : 1;
            unsigned u = v % 16, border = 0;

            if (dim != 2) {
                for (unsigned a = 0; a < (dim == 1 ? 3 : 2); a++) {
                    border |= (w[a] == 6 ? 1 : w[a] == 7 ? 2 : 0) << (2 * a);
                }
                if (border && (mag != 1 || min != 1)) {
                    border |= 64;
                }
            }
            reset();
            wr(TX_ENABLE, 1u << u);
            wr(TX_FORMAT1_0 + 4 * u, 0x0A | dim << 25);
            wr(TX_FILTER0_0 + 4 * u,
               w[0] | w[1] << 3 | w[2] << 6 | mag << 9 | min << 11);
            char *s = one_tex(tex_inst(1, u, 1, 2));
            snprintf(want, sizeof(want),
                     "r300_tex(tex%u, smp%u, u, %u, t[1], false, 0.0, %uu);\n",
                     u, u, u, border);
            HAS(s, want);
            snprintf(want, sizeof(want), "%s<float> tex%u [[texture(%u)]]",
                     dims[dim], u, u);
            HAS(s, want);
            free(s);
        }
    }

    /* KIL, NOP, and what is not an instruction */
    reset();
    char *s = one_tex(tex_inst(2, 9, 17, 4));
    HAS(s, "    if (any(t[17] < 0.0)) discard_fragment();\n");
    HASNT(s, "tex9");
    free(s);
    reset();
    s = one_tex(tex_inst(0, 9, 17, 4));
    HASNT(s, "tex9");
    HASNT(s, "t[4] = r300_tex");
    free(s);
    for (unsigned op = 5; op < 8; op++) {
        const char *err = NULL;

        reset();
        wr(US_CONFIG, 1u << 3);
        wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
        wr(US_TEX_INST_0, tex_inst(op, 0, 0, 0));
        assert(!r300_us_to_msl(&st, &desc, &err));
        assert(!strcmp(err, "unknown texture instruction"));
    }
}

/* Which instructions the nodes run, and where instruction memory ends. */
static void nodes(void)
{
    static const char past[] = "US program runs past instruction memory";
    const char *err = NULL;
    char want[64];

    /* the node's TEX start and the program's TEX offset */
    reset();
    wr(US_CONFIG, 1u << 3);
    wr(US_CODE_OFFSET, 3u << 13);
    wr(US_CODE_ADDR_0 + 12, node(0, 1, 6, 1));
    wr(US_TEX_INST_0 + 4 * 9, tex_inst(2, 0, 29, 0));
    char *s = msl();
    HAS(s, "if (any(t[29] < 0.0))");
    HAS(s, "// node 0: 1 tex, 1 alu\n");
    free(s);

    /* FIRST_NODE_HAS_TEX only speaks for the first node */
    reset();
    wr(US_CONFIG, 1);
    wr(US_CODE_ADDR_0 + 8, node(0, 2, 0, 3));
    wr(US_CODE_ADDR_0 + 12, node(2, 1, 3, 2));
    s = msl();
    HAS(s, "// node 0: 0 tex, 2 alu\n");
    HAS(s, "// node 1: 2 tex, 1 alu\n");
    free(s);
    wr(US_CONFIG, 1 | 1u << 3);
    s = msl();
    HAS(s, "// node 0: 3 tex, 2 alu\n");
    free(s);

    /* the last word of each memory, and one past it */
    for (unsigned over = 0; over < 2; over++) {
        reset();
        wr(US_CONFIG, 1u << 3);
        wr(US_CODE_ADDR_0 + 12, node(0, 1, 31, 1 + over));
        s = r300_us_to_msl(&st, &desc, &err);
        assert(over ? !s && err && !strcmp(err, past) : s && !err);
        free(s);

        reset();
        wr(US_CODE_ADDR_0 + 12, node(63, 1 + over, 0, 1));
        s = r300_us_to_msl(&st, &desc, &err);
        assert(over ? !s && err && !strcmp(err, past) : s && !err);
        free(s);
        /* and its targets are counted without reading past the end */
        assert(r300_us_num_targets(&st) == 1);
    }

    /* every ALU word of an instruction is the one at its index */
    static const uint32_t alu[] = { US_ALU_RGB_ADDR_0, US_ALU_ALPHA_ADDR_0,
                                    US_ALU_RGB_INST_0, US_ALU_ALPHA_INST_0 };
    for (unsigned i = 1; i < R300_US_MAX_ALU; i += 7) {
        reset();
        wr(US_CODE_ADDR_0 + 12, node(i, 1, 0, 1));
        for (unsigned r = 0; r < 4; r++) {
            s = msl();
            wr(alu[r] + 4 * i, 0x00140281);
            char *t = msl();
            assert(strcmp(s, t));
            free(s);
            free(t);
        }
    }

    /* temporaries take the varyings the rasteriser routes to them */
    reset();
    desc.route[0] = 3;
    desc.route[31] = 0;
    s = msl();
    HAS(s, "    t[0] = vin[3];\n");
    HAS(s, "    t[31] = vin[0];\n");
    HASNT(s, "t[1] = vin[");
    free(s);

    /* user clip planes: only the six enables of VAP_CLIP_CNTL */
    for (unsigned bit = 0; bit < 10; bit++) {
        reset();
        wr(VAP_CLIP_CNTL, 1u << bit);
        s = msl();
        snprintf(want, sizeof(want), "o.clip[i] = x.ucp[i];");
        assert(!strstr(s, want) == (bit >= 6));
        free(s);
    }
}

/* Outputs: which colour buffers are bound and what each takes. */
static void targets(void)
{
    char want[96];

    for (unsigned k = 0; k < 4; k++) {
        for (unsigned alpha = 0; alpha < 2; alpha++) {
            for (unsigned mw = 0; mw < 4; mw++) {
                unsigned n = k + 1 > mw + 1 ? k + 1 : mw + 1;

                reset();
                wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
                if (alpha) {
                    wr(US_ALU_ALPHA_ADDR_0, 1u << 24 | k << 25);
                } else {
                    wr(US_ALU_RGB_ADDR_0, 4u << 26 | k << 29);
                }
                wr(RB3D_CCTL, mw << 5);
                assert(r300_us_num_targets(&st) == n);
                char *s = msl();
                snprintf(want, sizeof(want), "uint z [[color(%u)]]", n);
                HAS(s, want);
                HAS(s, "#define R300_WRITES_W 0\n");
                for (unsigned j = 0; j < n; j++) {
                    /* copies of target A, then own output, else kept */
                    int src = mw && j <= mw ? 0 : j == k || !j ? (int)j : -1;

                    if (src < 0) {
                        snprintf(want, sizeof(want),
                                 "o.c%u = fb%u;      // target %u: not written",
                                 j, j, j);
                    } else {
                        snprintf(want, sizeof(want), "{   // target %u\n"
                                 "        float4 s = oc[%d];\n", j, src);
                    }
                    HAS(s, want);
                }
                free(s);

                /* an UNUSED format unbinds a target that is not A */
                wr(US_OUT_FMT_0 + 4 * k, 15);
                assert(r300_us_num_targets(&st) == (k ? mw + 1 : n));
            }
        }
    }
    reset();
    wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
    wr(US_ALU_ALPHA_ADDR_0, 1u << 27);
    char *s = msl();
    HAS(s, "#define R300_WRITES_W 1\n");
    free(s);
    assert(r300_us_num_targets(&st) == 1);
}

static void views(void)
{
    for (unsigned cf = 0; cf < 32; cf++) {
        for (unsigned of = 0; of < 64; of++) {
            unsigned c = cf & 15, o = of & 31, bpp = 99;
            unsigned want_bpp = c == 9 ? 1 : c == 3 || c == 4 || c == 13 ||
                                c == 15 ? 2 : c == 10 ? 8 : c == 7 ? 16 : 4;
            uint32_t want = c == 9 ? R300_RTV_R8U
                : want_bpp == 2 ? R300_RTV_R16U
                : c == 6 ? (o <= 2 ? R300_RTV_RGBA8 : R300_RTV_R32U)
                : c == 10 ? R300_RTV_RG32U : c == 7 ? R300_RTV_RGBA32U
                : R300_RTV_NONE;

            assert(r300_cb_view(cf, of, &bpp) == want);
            assert(bpp == want_bpp);
        }
    }
}

/* The colour buffer's code: its declarations and unpack/pack functions. */
static char *cb_block(const char *s, unsigned k)
{
    char key[64];
    const char *p, *e;

    snprintf(key, sizeof(key), "// colour buffer %u:", k);
    p = strstr(s, key);
    assert(p);
    snprintf(key, sizeof(key), "static r300_cb%u_t r300_cb%u_pack(", k, k);
    e = strstr(p, key);
    assert(e);
    e = strstr(e, "\n}\n\n");
    assert(e);
    return strndup(p, e - p);
}

/*
 * The words of the other formats go through code per format, output
 * format, swap and signedness.  It runs on the GPU only, so it is pinned
 * here: one number per colour format over every such combination.  After
 * a change that is meant, look at the text (R300_DUMP=cf) and take the
 * number the failure prints.
 */
static void colour_buffers(void)
{
    static const struct {
        unsigned cf;
        uint64_t pin;
    } pins[] = {
        { 3, 0x5978562f0fb902f1ull },
        { 4, 0x081e88738c4486f9ull },
        { 6, 0x6f85771df03805d5ull },
        { 7, 0xb977df915d9fe371ull },
        { 9, 0x450f7eea502bbbc5ull },
        { 10, 0x72f8c4821b9079e9ull },
        { 13, 0x05a492fdd16466cdull },
        { 15, 0x19d43d52badae189ull },
    };
    const char *dump = getenv("R300_DUMP");
    bool bad = false;

    for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        unsigned cf = pins[i].cf;
        uint64_t h = 0xCBF29CE484222325ull;

        for (unsigned v = 0; v < 2 * 32 * 4 * 16; v++) {
            unsigned k = v & 1, of = v >> 1 & 31, e = v >> 6 & 3, sg = v >> 8;
            char want[128];
            uint32_t bpp;

            /* 8888 is below; B-D left UNUSED take A's format */
            if (r300_cb_view(cf, of, &bpp) == R300_RTV_RGBA8 ||
                (k && of == 15)) {
                continue;
            }
            reset();
            wr(RB3D_CCTL, 1u << 5);
            wr(US_OUT_FMT_0 + 4 * k, of | 0x1Bu << 8 | sg << 16);
            /* the other target keeps a format of its own */
            wr(US_OUT_FMT_0 + 4 * !k, 0);
            wr(RB3D_COLORPITCH0 + 4 * k, cf << 21 | e << 19 | 640);
            char *s = msl(), *b = cb_block(s, k);
            bool fp = of >= 16 && of <= 21;
            bool blend = cf == 3 || cf == 4 || cf == 15 || cf == 9 ||
                         (cf == 13 && of == 0);

            snprintf(want, sizeof(want), "#define R300_CB%u_CLAMP %d\n"
                     "#define R300_CB%u_BLEND %d\n", k, !fp, k, blend);
            HAS(b, want);
            snprintf(want, sizeof(want), "return r300_from_hw(h, %s);",
                     k ? "uint4(3u, 2u, 1u, 0u)" : "u.out_sel");
            HAS(b, want);
            if (dump && (unsigned)atoi(dump) == cf) {
                puts(b);
            }
            for (const char *p = b; *p; p++) {
                h = (h ^ (unsigned char)*p) * 0x100000001B3ull;
            }
            free(s);
            free(b);
        }
        if (h != pins[i].pin) {
            fprintf(stderr, "colour format %u: the code changed, now "
                    "0x%016llx\n", cf, (unsigned long long)h);
            bad = true;
        }
    }
    assert(!bad);

    /* 8888: two lines, with the swizzle and the swap of the target */
    for (unsigned e = 0; e < 4; e++) {
        for (unsigned none = 0; none < 2; none++) {
            char want[200];

            reset();
            wr(RB3D_CCTL, 1u << 5);
            for (unsigned k = 0; k < 2; k++) {
                wr(US_OUT_FMT_0 + 4 * k, 0x39u << 8);
                wr(RB3D_COLORPITCH0 + 4 * k, (none ? 0u : 6u) << 21 |
                   e << 19 | 640);
            }
            char *s = msl();
            HAS(s, "typedef float4 r300_cb0_t;\n#define R300_CB0_CLAMP 1\n"
                   "#define R300_CB0_BLEND 1\n");
            HAS(s, "static float4 r300_cb0_pack(float4 c, constant "
                   "R300FSUniforms &u) { return r300_pack(c, u.out_sel, "
                   "u.rt_swap32); }\n");
            snprintf(want, sizeof(want), "return r300_unpack(fb, "
                     "uint4(1u, 2u, 3u, 0u), %uu); }\n", e == 0 || e == 2);
            HAS(s, want);
            free(s);
        }
    }
}

/* The cache against the translator, after a change to one register. */
static void same_as_translated(uint32_t reg)
{
    const char *err, *err2;
    uint32_t id;
    bool ow;
    const char *c = r300_us_msl_cached(&st, &desc, &id, &ow, &err);
    char *s = r300_us_to_msl(&st, &desc, &err2);

    if (!c != !s || (s && strcmp(c, s))) {
        fprintf(stderr, "stale program after register 0x%x changed\n", reg);
        abort();
    }
    free(s);
}

/* A program that reads all of TEX and ALU memory, in four nodes. */
static void everything(void)
{
    reset();
    wr(US_CONFIG, 3 | 1u << 3);
    for (unsigned n = 0; n < 4; n++) {
        wr(US_CODE_ADDR_0 + 4 * n, node(16 * n, 15 + (n < 3), 8 * n,
                                        7 + (n < 3)));
    }
    for (unsigned i = 0; i < R300_US_MAX_TEX; i++) {
        wr(US_TEX_INST_0 + 4 * i, tex_inst(1, i % 16, 1, 2));
    }
    wr(TX_ENABLE, 0xFFFF);
    for (unsigned u = 0; u < 16; u++) {
        wr(TX_FORMAT1_0 + 4 * u, u < 8 ? 0x0A : 0x0E);
    }
    wr(RB3D_CCTL, 3u << 5);
    for (unsigned k = 0; k < 4; k++) {
        wr(RB3D_COLORPITCH0 + 4 * k, 6u << 21 | 640);
        wr(US_OUT_FMT_0 + 4 * k, 0x39u << 8);
    }
}

static void change(uint32_t reg, uint32_t bits)
{
    everything();
    same_as_translated(0);
    wr(reg, r300_reg(&st, reg) ^ bits);
    same_as_translated(reg);
}

static void cache(void)
{
    static const uint32_t alu[] = { US_ALU_RGB_ADDR_0, US_ALU_ALPHA_ADDR_0,
                                    US_ALU_RGB_INST_0, US_ALU_ALPHA_INST_0 };

    change(US_CONFIG, 1);
    change(US_CODE_OFFSET, 1);
    for (unsigned n = 0; n < 4; n++) {
        change(US_CODE_ADDR_0 + 4 * n, 1);
        change(US_OUT_FMT_0 + 4 * n, 1u << 8);
        change(RB3D_COLORPITCH0 + 4 * n, 1u << 19);
    }
    for (unsigned i = 0; i < R300_US_MAX_TEX; i++) {
        change(US_TEX_INST_0 + 4 * i, 4);
    }
    for (unsigned r = 0; r < 4; r++) {
        for (unsigned i = 0; i < R300_US_MAX_ALU - 1; i++) {
            change(alu[r] + 4 * i, 0x00140281);
        }
    }
    change(TX_ENABLE, 1);
    for (unsigned u = 0; u < 16; u++) {
        change(TX_FILTER0_0 + 4 * u, u < 8 ? 6 : 2);
        change(TX_FORMAT1_0 + 4 * u, u < 8 ? 1u << 25 : 1u << 22);
        if (u >= 8) {
            change(TX_OFFSET_0 + 4 * u, 1);
            change(TX_OFFSET_0 + 4 * u, 2);
        }
    }
    change(RB3D_CCTL, 1u << 5);
    change(VAP_CLIP_CNTL, 1);
    everything();
    same_as_translated(0);
    desc.route[5] = 2;
    same_as_translated(0);

    /* one translation per program; ids tell them apart */
    const char *err;
    uint32_t id[2], again;
    bool ow;

    for (unsigned w = 0; w < 2; w++) {
        reset();
        wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
        wr(US_ALU_ALPHA_ADDR_0, (w ? 1u << 27 : 0) | 0x555);
        unsigned before = r300_us_cache_entries();
        if (before == R300_US_CACHE_MAX) {
            before = 0;                 /* the next one empties it first */
        }
        ow = !w;
        const char *a = r300_us_msl_cached(&st, &desc, &id[w], &ow, &err);
        assert(a && ow == w && r300_us_cache_entries() == before + 1);
        ow = !w;
        err = "stale";
        assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err) == a);
        assert(ow == w && !err && again == id[w]);
        assert(r300_us_cache_entries() == before + 1);
    }
    assert(id[0] != id[1]);

    /* whichever bit of these changes, the cached text is the translated one */
    static const uint32_t part[] = { RB3D_COLORPITCH0, RB3D_CCTL,
                                     VAP_CLIP_CNTL };
    for (unsigned r = 0; r < 3; r++) {
        for (unsigned b = 0; b < 32; b++) {
            change(part[r], 1u << b);
        }
    }

    /* a pitch, a tile bit or another clip control is the same program */
    reset();
    wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
    assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err));
    unsigned entries = r300_us_cache_entries();
    for (unsigned i = 1; i < 64; i++) {
        uint32_t first = again;
        wr(RB3D_COLORPITCH0, (r300_reg(&st, RB3D_COLORPITCH0) & ~0x3FFEu) |
                             (i * 64));
        wr(RB3D_CCTL, i << 8);
        wr(VAP_CLIP_CNTL, i << 16);
        assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err));
        assert(again == first && r300_us_cache_entries() == entries);
    }

    /* a full cache is emptied, and translates again */
    for (unsigned i = 0; r300_us_cache_entries() < R300_US_CACHE_MAX; i++) {
        desc.route[i % 8] = i / 8 % 10;
        desc.route[8 + i / 80 % 8] = i / 640 % 10;
        assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err));
    }
    reset();
    wr(VAP_CLIP_CNTL, 2);
    assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err));
    assert(r300_us_cache_entries() == 1);
    wr(VAP_CLIP_CNTL, 4);
    assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err));
    assert(r300_us_cache_entries() == 2);
    reset();
    wr(US_CODE_ADDR_0 + 12, node(0, 1, 0, 1));
    wr(US_ALU_ALPHA_ADDR_0, 0x555);
    assert(r300_us_msl_cached(&st, &desc, &again, &ow, &err));
    assert(again != id[0] && r300_us_cache_entries() == 3);
}

int main(void)
{
    textures();
    nodes();
    targets();
    views();
    colour_buffers();
    cache();
    puts("test_us_state: OK");
    return 0;
}
