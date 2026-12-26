/*
 * The vertex shader interpreter against a slow plain reference.
 *
 * Random PVS programs, with relative addressing, dual and macro instructions
 * and flow control, run through r300_pvs_run() and through a second
 * interpreter here that decodes every word each time it meets it; the output
 * vertex and the flags must come out the same.  Code and constant memory are
 * allocated to size.
 *
 * Build both without contraction of a * b + c, or the last bit may differ.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../hw/display/r300/r300_pvs.h"
#include "../../hw/display/r300/r300_sb.h"
#include "pvs_msl_eval.h"

typedef struct {
    float temp[128][4], alt[20][4];
    int a0[4], al;
    const R300PVSProgram *prog;
    const float (*in)[4];
    float (*out)[4];
    uint32_t flags;
} Ref;

/* ---- the reference --------------------------------------------------- */

static int ref_address(const Ref *r, unsigned mode, unsigned sel, int index)
{
    return mode == 1 ? index + r->a0[sel] : mode == 2 ? index + r->al : index;
}

/* one source operand before swizzle, abs and negate */
static void ref_read(const Ref *r, uint32_t word, float v[4])
{
    unsigned type = word & 3;
    unsigned mode = ((word >> 4) & 1) + 2 * (word >> 31);
    int i = ref_address(r, mode, (word >> 29) & 3, (word >> 5) & 255);
    const float *p = NULL;

    if (type == 0 && i >= 0 && i < 128) {
        p = r->temp[i];
    } else if (type == 1 && i >= 0 && i < 32) {
        p = r->in[i];
    } else if (type == 2 && i >= 0 && i <= r->prog->max_const) {
        p = r->prog->consts[i];
    } else if (type == 3 && i >= 0 && i < 20) {
        p = r->alt[i];
    }
    for (int k = 0; k < 4; k++) {
        v[k] = p ? p[k] : 0.0f;
    }
}

static float ref_component(const float v[4], uint32_t word, int k)
{
    unsigned sel = (word >> (13 + 3 * k)) & 7;
    float x = sel < 4 ? v[sel] : sel == 5 ? 1.0f : 0.0f;

    if (word & (1u << 3)) {
        x = fabsf(x);
    }
    return word & (1u << (25 + k)) ? -x : x;
}

static void ref_source(const Ref *r, uint32_t word, float o[4])
{
    float v[4];

    ref_read(r, word, v);
    for (int k = 0; k < 4; k++) {
        o[k] = ref_component(v, word, k);
    }
}

static float ref_pow(float b, float e)
{
    if (b == 0.0f) {
        return e < 0.0f ? INFINITY : 0.0f;
    }
    if (e == 0.0f) {
        return 1.0f;
    }
    return b < 0.0f ? -powf(-b, e) : powf(b, e);
}

static float ref_unit(float x)
{
    return fminf(fmaxf(x, 0.0f), 1.0f);
}

static void ref_math(Ref *r, unsigned op, float a, float b, float c,
                     float o[4])
{
    float x = 0.0f;
    int e;

    switch (op) {
    case 0:
        break;
    case 1:
        o[0] = exp2f(floorf(a));
        o[1] = a > 128.0f ? 0.0f : a - floorf(a);
        o[2] = exp2f(a);
        o[3] = 1.0f;
        return;
    case 2:
        if (a == 0.0f) {
            o[0] = o[2] = -FLT_MAX;
            o[1] = o[3] = 1.0f;
            return;
        }
        o[1] = frexpf(fabsf(a), &e) * 2.0f;
        o[0] = e - 1;
        o[2] = log2f(fabsf(a));
        o[3] = 1.0f;
        return;
    case 3:
        x = expf(a);
        break;
    case 4:
        o[0] = o[3] = 1.0f;
        o[1] = fmaxf(b, 0.0f);
        o[2] = b > 0.0f ? ref_pow(fmaxf(a, 0.0f),
                                  fminf(fmaxf(c, -128.0f), 128.0f)) : 0.0f;
        return;
    case 5:
        x = ref_pow(a, c);
        break;
    case 6:
        x = a == 0.0f ? FLT_MAX : 1.0f / a;
        break;
    case 7:
        x = a == 0.0f ? 0.0f : 1.0f / a;
        break;
    case 8:
        x = a == 0.0f ? FLT_MAX : 1.0f / sqrtf(fabsf(a));
        break;
    case 9:
        x = a == 0.0f ? 0.0f : 1.0f / sqrtf(fabsf(a));
        break;
    case 10:
        x = a * b;
        break;
    case 11:
        x = exp2f(a);
        break;
    case 12:
        x = a == 0.0f ? -FLT_MAX : log2f(fabsf(a));
        break;
    case 13:
        x = a < b ? 0.0f : ref_pow(a, c);
        break;
    case 14:
        x = a < b ? 0.0f : a > 1.0f ? 1.0f : ref_pow(a, c);
        break;
    case 15:
        x = a <= 0.0f ? 0.0f : a > 1.0f ? 1.0f : ref_pow(a, c);
        break;
    case 16:
        x = sinf(fminf(fmaxf(a, (float)-M_PI), (float)M_PI));
        break;
    case 17:
        x = cosf(fminf(fmaxf(a, (float)-M_PI), (float)M_PI));
        break;
    case 18:
        x = log2f(fabsf(a));
        break;
    case 19:
        x = 1.0f / a;
        break;
    case 20:
        x = 1.0f / sqrtf(fabsf(a));
        break;
    default:
        r->flags |= R300_PVS_UNSUP_OPCODE;
        break;
    }
    o[0] = o[1] = o[2] = o[3] = x;
}

static float ref_lane(Ref *r, unsigned op, float a, float b, float c)
{
    switch (op) {
    case 0:
        return 0.0f;
    case 2:
        return a * b;
    case 3:
        return a + b;
    case 4:
        return a * b + c;
    case 6:
        return a - floorf(a);
    case 7:
        return fmaxf(a, b);
    case 8:
        return fminf(a, b);
    case 9:
        return a >= b;
    case 10:
        return a < b;
    case 11:
        return 2.0f * (a * b) + c;
    case 13:
        return floorf(a);
    case 14:
        return floorf(a + 0.5f);
    case 23:
        return a == 0.0f ? b : c;
    case 24:
        return a > 0.0f ? b : c;
    case 25:
        return a >= 0.0f ? b : c;
    case 26:
        return a > b;
    case 27:
        return a == b;
    case 28:
        return a != b;
    default:
        r->flags |= R300_PVS_UNSUP_OPCODE;
        return 0.0f;
    }
}

static void ref_vector(Ref *r, unsigned op, const float a[4],
                       const float b[4], const float c[4], float o[4])
{
    if (op == 1) {                              /* dot product */
        float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
        o[0] = o[1] = o[2] = o[3] = d;
    } else if (op == 5) {                       /* distance vector */
        o[0] = 1.0f;
        o[1] = a[1] * b[1];
        o[2] = a[2];
        o[3] = b[3];
    } else if (op == 12) {                      /* multiply and clamp */
        float x = c[3] < a[3] * b[3] ? c[3] :
                  c[0] >= a[0] * b[0] ? c[0] : a[0] * b[0];
        o[0] = o[1] = o[2] = o[3] = x;
    } else {
        for (int k = 0; k < 4; k++) {
            o[k] = ref_lane(r, op, a[k], b[k], c[k]);
        }
    }
}

static void ref_write(Ref *r, uint32_t w, const float v[4])
{
    unsigned type = (w >> 8) & 15;
    unsigned mode = (w >> 31) + 2 * ((w >> 12) & 1);
    int i = ref_address(r, mode, (w >> 29) & 3, (w >> 13) & 127);

    for (int k = 0; k < 4; k++) {
        if (!(w & (1u << (20 + k)))) {
            continue;
        }
        if (type == 1) {
            float f = floorf(v[k]);
            r->a0[k] = f < -256.0f ? -256 : f > 255.0f ? 255 : (int)f;
        } else if (type == 0 && i >= 0 && i < 128) {
            r->temp[i][k] = v[k];
        } else if (type == 2 && i >= 0 && i < 32) {
            r->out[i][k] = v[k];
        } else if (type == 3 && i >= 0 && i < 32) {
            r->out[i][k] = v[0];
        } else if (type == 4 && i >= 0 && i < 20) {
            r->alt[i][k] = v[k];
        }
    }
}

static void ref_instruction(Ref *r, const uint32_t *words)
{
    uint32_t w = words[0];
    unsigned op = w & 63;
    bool math = w & (1u << 6), macro = w & (1u << 7);
    bool dual = !math && !macro && (w & (1u << 28));
    float a[4], b[4], c[4] = { 0 }, v[4];

    if (w & (1u << 26)) {
        r->flags |= R300_PVS_UNSUP_PRED;
    }
    if (macro && !math) {
        op = op & 1 ? 11 : 4;
    }
    ref_source(r, words[1], a);
    ref_source(r, words[2], b);
    if (!dual) {
        ref_source(r, words[3], c);
    }
    if (math) {
        ref_math(r, op, a[3], b[3], c[3], v);
        for (int k = 0; (w & (1u << 25)) && k < 4; k++) {
            v[k] = ref_unit(v[k]);
        }
        ref_write(r, w, v);
        return;
    }
    ref_vector(r, op, a, b, c, v);
    for (int k = 0; (w & (1u << 24)) && k < 4; k++) {
        v[k] = ref_unit(v[k]);
    }
    if (dual) {
        /*
         * The third word is a scalar math operation on its X and Y, with an
         * opcode, destination and component in the spare bits.
         */
        uint32_t s = words[3];
        unsigned dual_op = ((s >> 21) & 15) | ((s >> 2) & 1) << 4;
        float raw[4], m[4];

        ref_read(r, s, raw);
        float x = ref_component(raw, s, 0);
        /* component 1 takes swizzle 1 and negate bit 1 */
        float y = ref_component(raw, s, 1);
        ref_math(r, dual_op, x, y, y, m);
        if (w & (1u << 25)) {
            for (int k = 0; k < 4; k++) {
                m[k] = ref_unit(m[k]);
            }
        }
        ref_write(r, w, v);
        r->alt[(s >> 19) & 3][(s >> 27) & 3] = m[(s >> 27) & 3];
        return;
    }
    ref_write(r, w, v);
}

/*
 * Flow control: ADDRS holds the activation instruction, the target or count,
 * the last instruction of the loop or subroutine, and the start or return.
 */
static uint32_t ref_run(Ref *r)
{
    const R300PVSProgram *p = r->prog;
    struct { int k; unsigned left; int al; } loop[16];
    int sub[16];
    unsigned loops = 0, subs = 0, steps = 0;
    unsigned pc = p->first_inst;

    while (pc <= p->last_inst && pc < 256) {
        if (++steps > 65536) {
            r->flags |= R300_PVS_UNSUP_FLOW;
            break;
        }
        ref_instruction(r, &p->code[4 * pc]);
        unsigned next = pc + 1;
        bool done = false;

        if (p->fc_opc && loops) {
            int k = loop[loops - 1].k;
            if (((p->fc_addrs[k] >> 16) & 255) == pc) {
                r->al += (int8_t)(p->fc_loop[k] >> 8);
                if (--loop[loops - 1].left) {
                    next = p->fc_addrs[k] >> 24;
                } else {
                    r->al = loop[--loops].al;
                }
                done = true;
            }
        }
        if (p->fc_opc && !done && subs) {
            int k = sub[subs - 1];
            if (((p->fc_addrs[k] >> 16) & 255) == pc) {
                subs--;
                next = p->fc_addrs[k] >> 24;
                done = true;
            }
        }
        for (int k = 0; !done && k < 16; k++) {
            unsigned kind = (p->fc_opc >> (2 * k)) & 3;
            uint32_t a = p->fc_addrs[k];
            unsigned arg = (a >> 8) & 255;

            if (!kind || (a & 255) != pc) {
                continue;
            }
            done = true;
            if (kind == 1) {                    /* jump */
                next = arg;
            } else if (kind == 2) {             /* loop */
                if (arg && loops < 16) {
                    loop[loops].k = k;
                    loop[loops].left = arg;
                    loop[loops++].al = r->al;
                    r->al = p->fc_loop[k] & 255;
                    next = a >> 24;
                }
            } else if (subs < 16) {             /* call */
                sub[subs++] = k;
                next = arg;
            }
        }
        pc = next;
    }
    return r->flags;
}

/* ---- random programs ------------------------------------------------- */

static uint32_t seed = 0x9e3779b9;

static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static unsigned upto(unsigned n)
{
    return rnd() % n;
}

static float value(void)
{
    static const float pick[] = { -300.0f, -129.0f, -2.0f, -1.0f, -0.5f, 0.0f,
                                  0.25f, 0.5f, 1.0f, 2.0f, 3.5f, 128.0f,
                                  129.0f, 300.0f };
    return upto(2) ? pick[upto(14)] : (int)upto(0x10000) / 4096.0f - 8;
}

/* mostly the first few registers, so that instructions meet each other */
static unsigned reg_index(unsigned all)
{
    return upto(8) ? upto(5) : upto(all);
}

static uint32_t source_word(void)
{
    uint32_t w = upto(4);
    unsigned mode = upto(3) ? 0 : upto(4);

    w |= (mode & 1) << 4 | (uint32_t)(mode >> 1) << 31;
    w |= upto(4) << 29;
    w |= (upto(12) ? reg_index(40) : upto(256)) << 5;
    w |= upto(4) ? 0 : 1u << 3;                         /* abs */
    w |= upto(3) ? 0 : upto(16) << 25;                  /* negate */
    for (int k = 0; k < 4; k++) {
        w |= (upto(2) ? (unsigned)k : upto(8)) << (13 + 3 * k);
    }
    return w;
}

static void instruction(uint32_t *words)
{
    static const unsigned types[] = { 0, 1, 2, 2, 2, 3, 4 };
    static const unsigned vector_ops[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
        23, 24, 25, 26, 27, 28,
    };
    bool math = !upto(3);
    unsigned type = upto(8) ? types[upto(7)] : upto(16);
    unsigned mode = upto(4) ? 0 : upto(4);
    uint32_t w = math ? upto(upto(40) ? 21 : 64) :
                 upto(40) ? vector_ops[upto(21)] : upto(64);

    w |= (uint32_t)math << 6;
    w |= upto(8) ? 0 : 1u << 7;                         /* macro */
    w |= type << 8;
    w |= (mode >> 1) << 12;
    w |= (type == 1 || upto(8) ? reg_index(8) : upto(128)) << 13;
    w |= (upto(3) ? 15 : upto(16)) << 20;
    w |= upto(6) ? 0 : 1u << 24;
    w |= upto(6) ? 0 : 1u << 25;
    w |= upto(50) ? 0 : 1u << 26;                       /* predicated */
    w |= upto(4) ? 0 : 1u << 28;                        /* dual */
    w |= upto(4) << 29;
    w |= (uint32_t)(mode & 1) << 31;
    words[0] = w;
    for (int k = 1; k < 4; k++) {
        words[k] = source_word();
    }
}

static void compare(int n, float a[32][4], float b[32][4])
{
    for (int i = 0; i < 128; i++) {
        float x = (&a[0][0])[i], y = (&b[0][0])[i];
        /* the sign of a zero from fminf or fmaxf is the compiler's */
        if (memcmp(&x, &y, 4) && !(isnan(x) && isnan(y)) &&
            !(x == 0 && y == 0)) {
            fprintf(stderr, "program %d, output %d.%c: interpreter %g, "
                    "reference %g\n", n, i / 4, "xyzw"[i % 4], x, y);
            abort();
        }
    }
}

/* close: the host may add a dot product in another order */
static bool near(float x, float y)
{
    return x == y || (isnan(x) && isnan(y)) ||
           fabsf(x - y) <= 0.0001f * fmaxf(1.0f, fmaxf(fabsf(x), fabsf(y)));
}

/*
 * The same random programs, straight-line ones, as the text the GPU gets:
 * it must give what the interpreter gives.
 */
static void translation(void)
{
    Msl m = { 0 };
    int run = 0;

    for (int n = 0; n < 4000; n++) {
        uint32_t code[8 * 4];
        unsigned len = 1 + upto(n % 3 ? 2 : 8);
        int max_const = (int)upto(40) - 1;
        float consts[40][4], in[32][4], out[32][4], got[32][4];
        R300PVSProgram p = { .code = code, .last_inst = len - 1,
                             .consts = (const float (*)[4])consts,
                             .max_const = max_const };
        R300Sb sb;
        uint32_t in_used = 0;

        for (unsigned i = 0; i < len; i++) {
            instruction(&code[4 * i]);
        }
        for (int i = 0; i < 160; i++) {
            (&consts[0][0])[i] = value();
        }
        for (int i = 0; i < 128; i++) {
            (&in[0][0])[i] = value();
        }
        r300_sb_init(&sb);
        if (r300_pvs_to_msl(&p, &sb, &in_used)) {
            memset(out, 0, sizeof(out));
            /* what the interpreter cannot do, the translator must refuse */
            assert(!r300_pvs_run(&p, (const float (*)[4])in, out));
            m.in = (const float (*)[4])in;
            m.in_used = in_used;
            m.consts = (const float (*)[4])consts;
            m.max_const = max_const;
            msl_run(&m, sb.buf, got);
            for (int i = 0; i < 128; i++) {
                float x = (&got[0][0])[i], y = (&out[0][0])[i];

                if (!near(x, y)) {
                    fprintf(stderr, "program %d, output %d.%c: translation "
                            "%g, interpreter %g\n%s", n, i / 4,
                            "xyzw"[i % 4], x, y, sb.buf);
                    abort();
                }
            }
            run++;
        }
        r300_sb_free(&sb);
    }
    printf("%d translated programs against the interpreter\n", run);
    assert(run > 1000);
}

int main(void)
{
    for (int n = 0; n < 1200; n++) {
        bool flow = n % 4 == 0;
        bool high = n % 50 == 1;        /* at the end of code memory */
        unsigned len = 1 + upto(10);
        unsigned base = high ? 256 - len : upto(4) ? 0 : upto(3);
        unsigned size = base + len;
        /* exactly to the last instruction, or all of code memory */
        uint32_t *code = calloc(high ? 256 : size, 16);
        int max_const = (int)upto(40) - 1;
        float (*consts)[4] = malloc(max_const < 0 ? 1 : (max_const + 1) * 16);
        float in[32][4], out[32][4], want[32][4];
        R300PVSProgram p = { .code = code, .first_inst = base,
                             .last_inst = size - 1,
                             .consts = (const float (*)[4])consts,
                             .max_const = max_const };

        for (unsigned i = base; i < size; i++) {
            instruction(&code[4 * i]);
        }
        for (unsigned i = 0; flow && i < base; i++) {
            instruction(&code[4 * i]);
        }
        if (high && n % 100 == 1) {
            p.last_inst = 300;          /* stops at the end of memory */
        }
        for (int i = 0; i < 4 * (max_const + 1); i++) {
            consts[i / 4][i % 4] = value();
        }
        for (int i = 0; i < 128; i++) {
            (&in[0][0])[i] = value();
            (&out[0][0])[i] = value();
        }
        memcpy(want, out, sizeof(out));

        if (flow) {
            unsigned entries = 1 + upto(4);
            for (unsigned k = 0; k < entries; k++) {
                unsigned slot = upto(3) ? k : upto(16);
                unsigned kind = 1 + upto(3);
                unsigned at = upto(size), target = upto(size);
                unsigned last = upto(size), back = upto(size);
                if (kind == 2) {
                    target = upto(6);           /* iterations */
                }
                p.fc_opc |= kind << (2 * slot);
                p.fc_addrs[slot] = at | target << 8 | last << 16 |
                                   (uint32_t)back << 24;
                p.fc_loop[slot] = upto(4) | (upto(3) - 1) % 256 << 8;
            }
        }
        if (n % 97 == 0) {
            p.first_inst = p.last_inst + 1;     /* an empty program */
        }

        static Ref r;
        memset(&r, 0, sizeof(r));
        r.prog = &p;
        r.in = (const float (*)[4])in;
        r.out = want;
        uint32_t expected = ref_run(&r);
        /* runaway loops cost 65536 steps each: compare a few of them */
        static unsigned runaway;
        if (expected & R300_PVS_UNSUP_FLOW && ++runaway > 3) {
            free(code);
            free(consts);
            continue;
        }
        uint32_t flags = r300_pvs_run(&p, (const float (*)[4])in, out);
        compare(n, out, want);
        if (flags != expected) {
            fprintf(stderr, "program %d: flags %x, reference %x\n",
                    n, flags, expected);
            abort();
        }
        free(code);
        free(consts);
    }
    translation();
    puts("vertex shader against the reference: PASS");
    return 0;
}
