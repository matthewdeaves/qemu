/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The last index, count and offset the guest can give that is still inside,
 * and the first that is not.  Every buffer is exactly as long as the limit
 * says, so that a build with AddressSanitizer and the array bounds check
 * (tests/mutants.py) stops at a bounds test that is wrong by one.
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../hw/display/r300/r300_draw.h"
#include "../../hw/display/r300/r300_pvs.h"
#include "../../hw/display/r300/r300_sb.h"

/* PVS instruction words (R5xx guide 7.5); VE_ADD dst <- a + b. */
enum { TEMP, INPUT, CONST, ALT };
enum { D_TEMP = 0, D_A0 = 1, D_OUT = 2, D_ALT = 4 };
#define SRC(type, idx)  ((type) | ((uint32_t)(idx) << 5) | 0x00D10000u)
#define ZERO            (2u | (4u << 13) | (4u << 16) | (4u << 19) | (4u << 22))
#define REL             (1u << 4)       /* source: index + a0.x */
#define DST(type, idx)  (3u | ((type) << 8) | ((uint32_t)(idx) << 13) | \
                         (15u << 20))
#define DREL            (1u << 31)      /* destination: index + a0.x */

#define NCONST 8
static const int last_index[4] = {
    R300_PVS_NUM_TEMPS - 1, R300_PVS_NUM_INPUTS - 1, NCONST - 1,
    R300_PVS_NUM_ALT_TEMPS - 1,
};

/* Run n instructions from exact-sized buffers; returns o0.x. */
static float run(const uint32_t *code, unsigned n, float a0)
{
    uint32_t *c = malloc(n * 16);
    float (*in)[4] = calloc(R300_PVS_NUM_INPUTS, 16);
    float (*out)[4] = calloc(R300_PVS_NUM_OUTPUTS, 16);
    float (*k)[4] = calloc(NCONST, 16);
    float r;

    memcpy(c, code, n * 16);
    for (int i = 0; i < R300_PVS_NUM_INPUTS; i++) {
        in[i][0] = 100 + i;
    }
    for (int i = 0; i < NCONST; i++) {
        k[i][0] = 200 + i;
    }
    in[0][1] = a0;                      /* the guest's address register */
    R300PVSProgram p = { c, 0, n - 1, (const float (*)[4])k, NCONST - 1 };
    r300_pvs_run(&p, (const float (*)[4])in, out);
    r = out[0][0];
    free(c);
    free(in);
    free(out);
    free(k);
    return r;
}

/* The source of "A0.x = i0.y": the second input component. */
#define I0_Y ((SRC(INPUT, 0) & ~(7u << 13)) | (1u << 13))

static void pvs_sources(void)
{
    /* Register 0 and the last register of each file, as filled below. */
    static const float first[4] = { 202, 100, 200, 203 };
    static const float value[4] = {
        200, 100 + R300_PVS_NUM_INPUTS - 1, 200 + NCONST - 1, 201,
    };
    /*
     * Both ends of both temporary files.  Each file lies before something
     * that is not zero, so a read one past its end shows.
     */
    const uint32_t fill[] = {
        DST(D_TEMP, R300_PVS_NUM_TEMPS - 1), SRC(CONST, 0), ZERO, 0,
        DST(D_ALT, R300_PVS_NUM_ALT_TEMPS - 1), SRC(CONST, 1), ZERO, 0,
        DST(D_TEMP, 0), SRC(CONST, 2), ZERO, 0,
        DST(D_ALT, 0), SRC(CONST, 3), ZERO, 0,
    };

    for (int type = TEMP; type <= ALT; type++) {
        int last = last_index[type];
        uint32_t code[24];

        memcpy(code, fill, sizeof(fill));
        /* Named outright. */
        const uint32_t abs[] = { DST(D_OUT, 0), SRC(type, last), ZERO, 0 };
        memcpy(&code[16], abs, sizeof(abs));
        assert(run(code, 5, 0) == value[type]);
        code[17] = SRC(type, last + 1);
        assert(run(code, 5, 0) == 0);

        /* The same through A0: index 0 + a0.x. */
        const uint32_t rel[] = {
            DST(D_A0, 0), I0_Y, ZERO, 0,
            DST(D_OUT, 0), SRC(type, 0) | REL, ZERO, 0,
        };
        memcpy(&code[16], rel, sizeof(rel));
        assert(run(code, 6, 0) == first[type]);
        assert(run(code, 6, last) == value[type]);
        assert(run(code, 6, last + 1) == 0);
        assert(run(code, 6, -1) == 0);
    }
}

/* A0 = not-a-number is no number: it indexes nothing away from the base. */
static void pvs_a0_nan(void)
{
    const uint32_t code[] = {
        DST(D_A0, 0), I0_Y, ZERO, 0,
        DST(D_OUT, 0), SRC(CONST, 0) | REL, ZERO, 0,
    };

    assert(run(code, 2, __builtin_nanf("")) == 200);
}

/* A write past a register file, or before it, goes nowhere. */
static void pvs_destinations(void)
{
    static const struct { int type, count; } file[] = {
        { D_TEMP, R300_PVS_NUM_TEMPS }, { D_OUT, R300_PVS_NUM_OUTPUTS },
        { D_ALT, R300_PVS_NUM_ALT_TEMPS },
    };

    for (unsigned f = 0; f < 3; f++) {
        for (int e = 0; e < 2; e++) {
            int at = e ? file[f].count : -1;
            /*
             * alt[0] follows the temporaries and a0 follows the alternate
             * temporaries: read both after the write.
             */
            const uint32_t code[] = {
                DST(D_ALT, 0), SRC(CONST, 1), ZERO, 0,
                DST(D_A0, 0), I0_Y, ZERO, 0,
                DST(file[f].type, 0) | DREL, SRC(CONST, 0), ZERO, 0,
                DST(D_OUT, 0), SRC(ALT, 0), ZERO, 0,
            };
            const uint32_t a0[] = {
                DST(D_A0, 0), I0_Y, ZERO, 0,
                DST(file[f].type, 0) | DREL, SRC(CONST, 0), ZERO, 0,
                DST(D_OUT, 0), SRC(INPUT, 0) | REL, ZERO, 0,
            };

            if (file[f].type != D_ALT || at) {
                assert(run(code, 4, at) == 201);
            }
            if (at == R300_PVS_NUM_ALT_TEMPS) {
                assert(run(a0, 3, at) == 100 + R300_PVS_NUM_ALT_TEMPS);
            }
        }
    }
}

/* Instructions past the 256 the card has are neither read nor run. */
/* A temporary register past the file does not make the file longer. */
static void pvs_temp_count(void)
{
    static R300PVSPrepared prepared;

    for (int past = 0; past < 2; past++) {
        const uint32_t code[8] = {
            DST(D_OUT, 0), SRC(TEMP, R300_PVS_NUM_TEMPS - 1 + past), ZERO, 0,
            DST(D_OUT, 1), SRC(ALT, R300_PVS_NUM_ALT_TEMPS - 1 + past), ZERO, 0,
        };
        R300PVSProgram p = { code, 0, 1, NULL, NCONST - 1 };

        r300_pvs_prepare(&prepared, &p);
        assert(past ? prepared.num_temps <= 1 :
                      prepared.num_temps == R300_PVS_NUM_TEMPS);
        assert(prepared.num_alt == (past ? 0 : R300_PVS_NUM_ALT_TEMPS));
    }
}

static void pvs_code_end(void)
{
    uint32_t *code = calloc(R300_PVS_MAX_INSTS, 16);
    float in[R300_PVS_NUM_INPUTS][4] = { { 5 } };
    float out[R300_PVS_NUM_OUTPUTS][4] = { { 1 } };
    R300PVSProgram p = { code, R300_PVS_MAX_INSTS, R300_PVS_MAX_INSTS + 4,
                         NULL, -1 };
    R300Sb sb;
    uint32_t used;

    r300_pvs_run(&p, (const float (*)[4])in, out);
    assert(out[0][0] == 1);
    p.first_inst = 0;
    r300_pvs_run(&p, (const float (*)[4])in, out);
    r300_sb_init(&sb);
    assert(r300_pvs_to_msl(&p, &sb, &used));
    r300_sb_free(&sb);
    free(code);
}

/* The translator's copy of the same limits. */
static void pvs_msl(void)
{
    static const char *name[4] = { "t", "i", "vs.c[", "at" };

    for (int type = TEMP; type <= ALT; type++) {
        for (int past = 0; past < 2; past++) {
            int idx = last_index[type] + past;
            const uint32_t code[4] = { DST(D_OUT, 0), SRC(type, idx), ZERO, 0 };
            R300PVSProgram p = { code, 0, 0, NULL, NCONST - 1 };
            char want[16];
            uint32_t used;
            R300Sb sb;

            r300_sb_init(&sb);
            assert(r300_pvs_to_msl(&p, &sb, &used));
            snprintf(want, sizeof(want), "%s%d", name[type], idx);
            assert((strstr(sb.buf, want) == NULL) == past);
            r300_sb_free(&sb);
        }
    }
    static const struct { int type, count; const char *name; } file[] = {
        { D_OUT, R300_PVS_NUM_OUTPUTS, "o" },
        { D_ALT, R300_PVS_NUM_ALT_TEMPS, "at" },
    };
    for (unsigned f = 0; f < 2; f++) {
        for (int past = 0; past < 2; past++) {
            int idx = file[f].count - 1 + past;
            const uint32_t code[4] = { DST(file[f].type, idx), SRC(CONST, 0),
                                       ZERO, 0 };
            R300PVSProgram p = { code, 0, 0, NULL, NCONST - 1 };
            char want[16];
            uint32_t used;
            R300Sb sb;

            r300_sb_init(&sb);
            assert(r300_pvs_to_msl(&p, &sb, &used));
            snprintf(want, sizeof(want), "%s%d.", file[f].name, idx);
            assert((strstr(sb.buf, want) == NULL) == past);
            r300_sb_free(&sb);
        }
    }
}

/* Every primitive type, into lists exactly as long as it may fill. */
static void assembly(void)
{
    static const unsigned prims[] = { 1, 2, 3, 4, 5, 6, 7, 12, 13, 14, 15 };

    for (unsigned k = 0; k < sizeof(prims) / sizeof(prims[0]); k++) {
        for (uint32_t n = 0; n <= 9; n++) {
            unsigned prim = prims[k];
            uint32_t tri = n > 2 ? n - 2 : 0, cls, np, m;

            switch (prim) {
            case 1:
                np = n;
                m = n;
                break;
            case 2:
                np = n / 2;
                m = 2 * np;
                break;
            case 3:
            case 12:
                np = n ? n - 1 : 0;
                np += prim == 12 && n > 2;
                m = 2 * np;
                break;
            case 4:
            case 7:
                np = n / 3;
                m = 3 * np;
                break;
            case 13:
                np = n / 4 * 2;
                m = 3 * np;
                break;
            case 14:
                np = n > 3 ? (n - 2) / 2 * 2 : 0;
                m = 3 * np;
                break;
            default:                    /* fan, polygon, strip */
                np = tri;
                m = 3 * np;
                break;
            }
            uint32_t *list = malloc(m * sizeof(*list) + !m);
            R300Prov *prov = malloc(np * sizeof(*prov) + !np);

            assert(r300_assemble_prov(prim, n, list, &cls, prov) == m);
            free(list);
            free(prov);
        }
    }
}

/* 3D_LOAD_VBPNTR naming more arrays than the card has. */
static void arrays(void)
{
    uint32_t d[1 + 3 * 16] = { 31 };
    R300Arrays *arr = malloc(sizeof(*arr));

    r300_load_vbpntr(arr, d, sizeof(d) / 4);
    assert(arr->count == R300_MAX_ARRAYS);
    free(arr);
}

/* A fragment program that ends exactly at the end of instruction memory. */
static void us_code_end(void)
{
    static R300State st;
    R300FSDesc desc;
    const char *err;
    char *msl;

    memset(desc.route, -1, sizeof(desc.route));
    for (unsigned over = 0; over < 2; over++) {
        /* one node: 64 ALU instructions; US_CODE_ADDR_3 */
        r300_state_reset(&st);
        r300_state_write(&st, 0x461C, 63u << 6);
        r300_state_write(&st, 0x4608, over);
        msl = r300_us_to_msl(&st, &desc, &err);
        assert((msl == NULL) == over);
        free(msl);
        /* and 32 texture instructions (FIRST_NODE_HAS_TEX) */
        r300_state_reset(&st);
        r300_state_write(&st, 0x4600, 1u << 3);
        r300_state_write(&st, 0x461C, 31u << 17);
        r300_state_write(&st, 0x4608, over << 13);
        msl = r300_us_to_msl(&st, &desc, &err);
        assert(over ? !msl : msl || !strstr(err, "instruction memory"));
        free(msl);
    }
}

/* Text that fills the string builder's buffer to the last byte. */
static void builder_full(void)
{
    R300Sb sb;

    r300_sb_init(&sb);
    r300_sb_printf(&sb, "x");
    size_t room = sb.cap - sb.len;

    r300_sb_printf(&sb, "%*s", (int)room, "y");
    assert(sb.len == room + 1 && strlen(sb.buf) == sb.len);
    assert(sb.buf[room] == 'y');
    r300_sb_free(&sb);
}

int main(void)
{
    pvs_sources();
    pvs_a0_nan();
    pvs_destinations();
    pvs_temp_count();
    pvs_code_end();
    pvs_msl();
    assembly();
    arrays();
    us_code_end();
    builder_full();
    assert(!r300_reg_name(0) && !r300_reg_name(0xFFFFFFFFu));
    puts("PASS");
    return 0;
}
