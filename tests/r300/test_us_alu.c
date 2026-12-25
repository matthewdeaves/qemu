/*
 * The fragment shader translator against a slow plain reference.
 *
 * Random US programs are translated to MSL.  Each ALU block of the source is
 * run by a small interpreter of the subset of MSL the translator writes, and
 * the registers it leaves are compared with the same instruction worked out
 * directly from the register fields.  The node list, the render targets and
 * the depth output are checked the same way.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../hw/display/r300/r300_us.h"

#define US_CONFIG           0x4600
#define US_CODE_OFFSET      0x4608
#define US_CODE_ADDR_0      0x4610
#define US_OUT_FMT_0        0x46A4
#define US_ALU_RGB_ADDR_0   0x46C0
#define US_ALU_ALPHA_ADDR_0 0x47C0
#define US_ALU_RGB_INST_0   0x48C0
#define US_ALU_ALPHA_INST_0 0x49C0
#define RB3D_CCTL           0x4E00

/* what the program reads and writes */
typedef struct {
    float t[32][4], c[32][4], oc[4][4], ow;
} Regs;

/* ---- the reference --------------------------------------------------- */

static const float *ref_source(const Regs *r, unsigned addr)
{
    return addr & 32 ? r->c[addr & 31] : r->t[addr & 31];
}

static float ref_mod(float v, unsigned mod)
{
    if (mod & 2) {
        v = fabsf(v);
    }
    return mod & 1 ? -v : v;
}

static float ref_omod(float v, unsigned omod)
{
    static const float scale[8] = { 1, 2, 4, 8, 0.5, 0.25, 0.125, 1 };
    return v * scale[omod];
}

static float ref_sat(float v)
{
    return fminf(fmaxf(v, 0.0f), 1.0f);
}

static float ref_presub(unsigned op, float s0, float s1)
{
    switch (op) {
    case 0:
        return 1.0f - 2.0f * s0;
    case 1:
        return s1 - s0;
    case 2:
        return s1 + s0;
    default:
        return 1.0f - s0;
    }
}

static void ref_alu(Regs *r, const uint32_t w[4])
{
    uint32_t ra = w[0], ri = w[1], aa = w[2], ai = w[3];
    float cs[3][4], as[3][4], ps[3], psa;
    float arg[3][3], aarg[3];

    for (int k = 0; k < 3; k++) {
        memcpy(cs[k], ref_source(r, (ra >> (6 * k)) & 63), 16);
        memcpy(as[k], ref_source(r, (aa >> (6 * k)) & 63), 16);
    }
    for (int i = 0; i < 3; i++) {
        ps[i] = ref_presub((ri >> 21) & 3, cs[0][i], cs[1][i]);
    }
    psa = ref_presub((ai >> 21) & 3, as[0][3], as[1][3]);

    for (int k = 0; k < 3; k++) {
        unsigned sel = (ri >> (7 * k)) & 31, mod = (ri >> (7 * k + 5)) & 3;
        for (int i = 0; i < 3; i++) {
            static const int gbr[3] = { 1, 2, 0 }, brg[3] = { 2, 0, 1 };
            float v;
            if (sel < 12) {
                v = cs[sel / 4][sel % 4 ? sel % 4 - 1 : i];
            } else if (sel < 15) {
                v = as[sel - 12][3];
            } else if (sel < 19) {
                v = ps[sel == 15 ? i : (int)sel - 16];
            } else if (sel == 19) {
                v = psa;
            } else if (sel <= 22) {
                v = sel == 20 ? 0.0f : sel == 21 ? 1.0f : 0.5f;
            } else if (sel < 26) {
                v = cs[sel - 23][gbr[i]];
            } else if (sel < 29) {
                v = cs[sel - 26][brg[i]];
            } else {
                unsigned n = sel - 29;
                v = i == 0 ? as[n][3] : cs[n][i == 1 ? 2 : 1];
            }
            arg[k][i] = ref_mod(v, mod);
        }
    }
    for (int k = 0; k < 3; k++) {
        unsigned sel = (ai >> (7 * k)) & 31, mod = (ai >> (7 * k + 5)) & 3;
        float v;
        if (sel < 9) {
            v = cs[sel / 3][sel % 3];
        } else if (sel < 12) {
            v = as[sel - 9][3];
        } else if (sel < 15) {
            v = ps[sel - 12];
        } else {
            v = sel == 15 ? psa : sel == 16 ? 0.0f : sel == 17 ? 1.0f : 0.5f;
        }
        aarg[k] = ref_mod(v, mod);
    }

    unsigned rop = (ri >> 23) & 15, aop = (ai >> 23) & 15;
    float *A = arg[0], *B = arg[1], *C = arg[2];
    float aA = aarg[0], aB = aarg[1], aC = aarg[2];
    float dp = A[0] * B[0] + A[1] * B[1];
    dp += rop == 3 ? C[2] : A[2] * B[2];
    if (rop == 2) {
        dp += aA * aB;
    }

    float ar, rr[3];
    switch (aop) {
    case 0:
        ar = aA * aB + aC;
        break;
    case 1:
        ar = dp;
        break;
    case 2:
        ar = fminf(aA, aB);
        break;
    case 3:
        ar = fmaxf(aA, aB);
        break;
    case 5:
        ar = aC > 0.5f ? aA : aB;
        break;
    case 6:
        ar = aC >= 0.0f ? aA : aB;
        break;
    case 7:
        ar = aA - floorf(aA);
        break;
    case 8:
        ar = exp2f(aA);
        break;
    case 9:
        ar = log2f(aA);
        break;
    case 10:
        ar = 1.0f / aA;
        break;
    case 11:
        ar = 1.0f / sqrtf(aA);
        break;
    default:
        ar = 0.0f;
        break;
    }
    for (int i = 0; i < 3; i++) {
        switch (rop) {
        case 0:
            rr[i] = A[i] * B[i] + C[i];
            break;
        case 1:
        case 2:
        case 3:
            rr[i] = dp;
            break;
        case 4:
            rr[i] = fminf(A[i], B[i]);
            break;
        case 5:
            rr[i] = fmaxf(A[i], B[i]);
            break;
        case 7:
            rr[i] = C[i] > 0.5f ? A[i] : B[i];
            break;
        case 8:
            rr[i] = C[i] >= 0.0f ? A[i] : B[i];
            break;
        case 9:
            rr[i] = A[i] - floorf(A[i]);
            break;
        case 10:
            rr[i] = ar;
            break;
        default:
            rr[i] = 0.0f;
            break;
        }
    }
    for (int i = 0; i < 3; i++) {
        rr[i] = ref_omod(rr[i], (ri >> 27) & 7);
        if (ri & (1u << 30)) {
            rr[i] = ref_sat(rr[i]);
        }
    }
    ar = ref_omod(ar, (ai >> 27) & 7);
    if (ai & (1u << 30)) {
        ar = ref_sat(ar);
    }

    for (int i = 0; i < 3; i++) {
        if (ra & (1u << (23 + i))) {
            r->t[(ra >> 18) & 31][i] = rr[i];
        }
        if (ra & (1u << (26 + i))) {
            r->oc[(ra >> 29) & 3][i] = rr[i];
        }
    }
    if (aa & (1u << 23)) {
        r->t[(aa >> 18) & 31][3] = ar;
    }
    if (aa & (1u << 24)) {
        r->oc[(aa >> 25) & 3][3] = ar;
    }
    if (aa & (1u << 27)) {
        r->ow = ar;
    }
}

/* ---- the interpreter of the generated source ------------------------- */

typedef struct {
    int n;
    float x[4];
} V;

typedef struct {
    const char *p;
    Regs *regs;
    struct { char name[8]; V v; } var[24];
    int nvar;
} In;

static V expr(In *in);

static void space(In *in)
{
    while (isspace((unsigned char)*in->p)) {
        in->p++;
    }
}

static bool eat(In *in, const char *s)
{
    space(in);
    if (strncmp(in->p, s, strlen(s))) {
        return false;
    }
    in->p += strlen(s);
    return true;
}

static void need(In *in, const char *s)
{
    if (!eat(in, s)) {
        fprintf(stderr, "expected '%s' at: %.60s\n", s, in->p);
        abort();
    }
}

static void word(In *in, char *out, size_t size)
{
    size_t n = 0;

    space(in);
    while (isalnum((unsigned char)*in->p) || *in->p == '_') {
        assert(n + 1 < size);
        out[n++] = *in->p++;
    }
    out[n] = 0;
    assert(n);
}

static int component(char c)
{
    const char *at = strchr("rgba", c);
    assert(c && at);
    return at - "rgba";
}

static V *variable(In *in, const char *name)
{
    for (int i = 0; i < in->nvar; i++) {
        if (!strcmp(in->var[i].name, name)) {
            return &in->var[i].v;
        }
    }
    return NULL;
}

static int number_in(In *in, int limit)
{
    int n, used;

    need(in, "[");
    assert(sscanf(in->p, "%d%n", &n, &used) == 1);
    in->p += used;
    need(in, "]");
    assert(n >= 0 && n < limit);
    return n;
}

static V four(const float *f)
{
    V v = { 4, { f[0], f[1], f[2], f[3] } };
    return v;
}

static V binary(V a, V b, int op)
{
    V r;

    assert(a.n == b.n || a.n == 1 || b.n == 1);
    r.n = a.n > b.n ? a.n : b.n;
    for (int i = 0; i < r.n; i++) {
        float x = a.x[a.n == 1 ? 0 : i], y = b.x[b.n == 1 ? 0 : i];
        switch (op) {
        case '+':
            r.x[i] = x + y;
            break;
        case '-':
            r.x[i] = x - y;
            break;
        case '*':
            r.x[i] = x * y;
            break;
        case '/':
            r.x[i] = x / y;
            break;
        case '>':
            r.x[i] = x > y;
            break;
        case 'G':
            r.x[i] = x >= y;
            break;
        case 'm':
            r.x[i] = fminf(x, y);
            break;
        default:
            r.x[i] = fmaxf(x, y);
            break;
        }
    }
    return r;
}

static V call(In *in, const char *name)
{
    V a[3], r;
    int n = 0;

    do {
        assert(n < 3);
        a[n++] = expr(in);
    } while (eat(in, ","));
    need(in, ")");
    r = a[0];
    if (!strcmp(name, "float3")) {
        r.n = 3;
        if (n == 1) {
            r.x[1] = r.x[2] = r.x[0];
        } else {
            assert(n == 3);
            r.x[1] = a[1].x[0];
            r.x[2] = a[2].x[0];
        }
    } else if (!strcmp(name, "min")) {
        r = binary(a[0], a[1], 'm');
    } else if (!strcmp(name, "max")) {
        r = binary(a[0], a[1], 'M');
    } else if (!strcmp(name, "select")) {
        assert(n == 3);
        for (int i = 0; i < 3; i++) {
            r.x[i] = a[2].x[i] ? a[1].x[i] : a[0].x[i];
        }
    } else if (!strcmp(name, "dot")) {
        assert(a[0].n == 3 && a[1].n == 3);
        r.n = 1;
        r.x[0] = a[0].x[0] * a[1].x[0] + a[0].x[1] * a[1].x[1] +
                 a[0].x[2] * a[1].x[2];
    } else {
        for (int i = 0; i < r.n; i++) {
            float x = r.x[i];
            if (!strcmp(name, "abs")) {
                x = fabsf(x);
            } else if (!strcmp(name, "fract")) {
                x = x - floorf(x);
            } else if (!strcmp(name, "exp2")) {
                x = exp2f(x);
            } else if (!strcmp(name, "log2")) {
                x = log2f(x);
            } else if (!strcmp(name, "rsqrt")) {
                x = 1.0f / sqrtf(x);
            } else if (!strcmp(name, "saturate")) {
                x = ref_sat(x);
            } else {
                fprintf(stderr, "unknown function %s\n", name);
                abort();
            }
            r.x[i] = x;
        }
    }
    return r;
}

static V primary(In *in)
{
    char name[12];
    V v = { 1, { 0 } };

    space(in);
    if (eat(in, "(")) {
        v = expr(in);
        need(in, ")");
    } else if (isdigit((unsigned char)*in->p)) {
        int used;
        assert(sscanf(in->p, "%f%n", &v.x[0], &used) == 1);
        in->p += used;
    } else {
        word(in, name, sizeof(name));
        if (eat(in, "(")) {
            v = call(in, name);
        } else if (!strcmp(name, "u")) {
            need(in, ".consts");
            v = four(in->regs->c[number_in(in, 32)]);
        } else if (!strcmp(name, "t")) {
            v = four(in->regs->t[number_in(in, 32)]);
        } else if (!strcmp(name, "psa") || variable(in, name)) {
            assert(variable(in, name));
            v = *variable(in, name);
        } else {
            fprintf(stderr, "unknown name %s\n", name);
            abort();
        }
    }
    if (eat(in, ".")) {
        V s = { 0, { 0 } };
        char sw[6];
        word(in, sw, sizeof(sw));
        for (; sw[s.n]; s.n++) {
            int c = component(sw[s.n]);
            assert(c < v.n);
            s.x[s.n] = v.x[c];
        }
        v = s;
    }
    return v;
}

static V unary(In *in)
{
    if (eat(in, "-")) {
        V v = unary(in);
        for (int i = 0; i < v.n; i++) {
            v.x[i] = -v.x[i];
        }
        return v;
    }
    return primary(in);
}

static V product(In *in)
{
    V v = unary(in);

    for (;;) {
        if (eat(in, "*")) {
            v = binary(v, unary(in), '*');
        } else if (eat(in, "/")) {
            v = binary(v, unary(in), '/');
        } else {
            return v;
        }
    }
}

static V sum(In *in)
{
    V v = product(in);

    for (;;) {
        if (eat(in, "+")) {
            v = binary(v, product(in), '+');
        } else if (eat(in, "-")) {
            v = binary(v, product(in), '-');
        } else {
            return v;
        }
    }
}

static V expr(In *in)
{
    V v = sum(in);

    if (eat(in, ">=")) {
        v = binary(v, sum(in), 'G');
    } else if (eat(in, ">")) {
        v = binary(v, sum(in), '>');
    }
    if (eat(in, "?")) {
        V a = expr(in);
        need(in, ":");
        V b = expr(in);
        assert(v.n == 1);
        return v.x[0] ? a : b;
    }
    return v;
}

static void statement(In *in)
{
    char name[12] = "";
    float *dst = NULL;
    int width = 0;

    word(in, name, sizeof(name));
    if (!strncmp(name, "float", 5)) {
        width = name[5] ? name[5] - '0' : 1;
        word(in, name, sizeof(name));
        assert(in->nvar < 24 && strlen(name) < 8 && !variable(in, name));
        need(in, "=");
        V v = expr(in);
        assert(v.n == width);
        snprintf(in->var[in->nvar].name, sizeof(in->var[0].name), "%s", name);
        in->var[in->nvar++].v = v;
    } else if (!strcmp(name, "t") || !strcmp(name, "oc")) {
        dst = name[0] == 't' ? in->regs->t[number_in(in, 32)]
                             : in->regs->oc[number_in(in, 4)];
        char sw[6];
        need(in, ".");
        word(in, sw, sizeof(sw));
        need(in, "=");
        V v = expr(in);
        assert(v.n == (int)strlen(sw));
        for (int i = 0; sw[i]; i++) {
            dst[component(sw[i])] = v.x[i];
        }
    } else if (!strcmp(name, "ow")) {
        need(in, "=");
        in->regs->ow = expr(in).x[0];
    } else {
        V *v = variable(in, name);
        assert(v);
        need(in, "=");
        V n = expr(in);
        assert(n.n == v->n);
        *v = n;
    }
    need(in, ";");
}

/* from after the "{ // alu:" line to the closing brace */
static void run_block(Regs *regs, const char *p)
{
    In in = { .p = p, .regs = regs };

    while (!eat(&in, "}")) {
        statement(&in);
    }
}

/* ---- random programs ------------------------------------------------- */

static uint32_t seed = 0x2545f491;

static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static float value(void)
{
    /* the values where the operations change their minds, and others */
    static const float pick[] = { -2.0f, -1.0f, -0.5f, -0.0f, 0.0f, 0.25f,
                                  0.5f, 0.75f, 1.0f, 1.5f, 3.0f, 100.0f };
    uint32_t r = rnd();

    return r & 1 ? pick[(r >> 1) % 12] : (int)(r >> 8 & 0xffff) / 4096.0f - 8;
}

static void same(float a, float b, const char *what, int n,
                 const uint32_t w[4])
{
    if (memcmp(&a, &b, 4) && !(isnan(a) && isnan(b)) && !(a == 0 && b == 0)) {
        fprintf(stderr, "%s of program %d: source gives %g, reference %g\n"
                "rgb %08x/%08x alpha %08x/%08x\n",
                what, n, a, b, w[0], w[1], w[2], w[3]);
        abort();
    }
}

static void write_alu(R300State *st, unsigned i, const uint32_t w[4])
{
    r300_state_write(st, US_ALU_RGB_ADDR_0 + 4 * i, w[0]);
    r300_state_write(st, US_ALU_RGB_INST_0 + 4 * i, w[1]);
    r300_state_write(st, US_ALU_ALPHA_ADDR_0 + 4 * i, w[2]);
    r300_state_write(st, US_ALU_ALPHA_INST_0 + 4 * i, w[3]);
}

static char *translate(const R300State *st, const char **err)
{
    R300FSDesc d;

    for (int i = 0; i < 32; i++) {
        d.route[i] = -1;
    }
    return r300_us_to_msl(st, &d, err);
}

/* one instruction at a time */
static void instructions(void)
{
    static R300State st;

    r300_state_reset(&st);
    for (int n = 0; n < 2000; n++) {
        uint32_t w[4] = { rnd(), rnd(), rnd(), rnd() };
        const char *err;
        Regs got, want = { 0 };

        /* every op and every select of the first operand in turn */
        w[1] = (w[1] & ~(31u | 15u << 23)) | n % 32 | (n / 32 % 16) << 23;
        w[3] = (w[3] & ~(31u | 15u << 23)) | (n / 3 % 32) | (n % 16) << 23;
        write_alu(&st, 0, w);

        float *f = &want.t[0][0];
        for (size_t i = 0; i < sizeof(want) / 4; i++) {
            f[i] = value();
        }
        got = want;

        char *msl = translate(&st, &err);
        assert(msl);
        const char *block = strstr(msl, "    { // alu:");
        assert(block);
        run_block(&got, strchr(block, '\n'));
        ref_alu(&want, w);
        for (int i = 0; i < 32 * 4; i++) {
            same((&got.t[0][0])[i], (&want.t[0][0])[i], "temporary", n, w);
        }
        for (int i = 0; i < 16; i++) {
            same((&got.oc[0][0])[i], (&want.oc[0][0])[i], "output", n, w);
        }
        same(got.ow, want.ow, "depth", n, w);
        free(msl);
    }
}

/* which instructions run, in which order, and where the results go */
static void programs(void)
{
    static R300State st;

    for (int n = 0; n < 500; n++) {
        r300_state_reset(&st);
        uint32_t config = rnd() & 3;
        uint32_t offset = n % 3 ? rnd() % 8 : rnd() % 64;
        unsigned nodes = config + 1;
        uint32_t addr[4] = { 0 };

        r300_state_write(&st, US_CONFIG, config);
        r300_state_write(&st, US_CODE_OFFSET, offset);
        for (unsigned i = 0; i < nodes; i++) {
            unsigned start = n % 5 ? rnd() % 24 : rnd() % 64;
            unsigned count = rnd() % (n % 7 ? 4 : 64);
            addr[4 - nodes + i] = start | count << 6;
        }
        for (unsigned i = 0; i < 4; i++) {
            r300_state_write(&st, US_CODE_ADDR_0 + 4 * i, addr[i]);
        }
        /* each instruction writes a random target, few of them */
        uint32_t ra[64], aa[64];
        for (unsigned i = 0; i < 64; i++) {
            uint32_t w[4] = { 0, 0, 0, 0 };
            unsigned what = rnd() % 16;
            if (what == 0) {
                w[0] = (1 + rnd() % 7) << 26 | (rnd() % 4) << 29;
            } else if (what == 1) {
                w[2] = 1u << 24 | (rnd() % 4) << 25;
            } else if (what == 2 && n % 4 == 0) {
                w[2] = 1u << 27;
            }
            w[0] |= i;                  /* says which instruction this is */
            ra[i] = w[0];
            aa[i] = w[2];
            write_alu(&st, i, w);
        }
        uint32_t cctl = rnd() % 8 ? 0 : rnd() % 4;
        r300_state_write(&st, RB3D_CCTL, cctl << 5);
        uint32_t fmt[4];
        for (unsigned k = 0; k < 4; k++) {
            fmt[k] = rnd() % 3 ? 15 : rnd() % 15;
            fmt[k] |= (rnd() % 4) << 8;
            r300_state_write(&st, US_OUT_FMT_0 + 4 * k, fmt[k]);
        }

        /* the reference */
        unsigned list[4 * 64], len = 0, written = 0;
        bool past = false, depth = false;
        for (unsigned i = 0; i < nodes; i++) {
            uint32_t a = addr[4 - nodes + i];
            unsigned start = (offset & 63) + (a & 63);
            unsigned count = ((a >> 6) & 63) + 1;
            past |= start + count > 64;
            for (unsigned k = start; k < start + count && k < 64; k++) {
                list[len++] = k;
                if ((ra[k] >> 26) & 7) {
                    written |= 1u << ((ra[k] >> 29) & 3);
                }
                if ((aa[k] >> 24) & 1) {
                    written |= 1u << ((aa[k] >> 25) & 3);
                }
                depth |= (aa[k] >> 27) & 1;
            }
        }
        unsigned targets = 1;
        for (unsigned k = 1; k < 4; k++) {
            if ((written >> k) & 1 && (fmt[k] & 31) != 15) {
                targets = k + 1;
            }
            assert(r300_us_out_fmt(&st, k) ==
                   ((fmt[k] & 31) == 15 ? fmt[0] : fmt[k]));
        }
        assert(r300_us_out_fmt(&st, 0) == fmt[0]);
        if (cctl + 1 > targets) {
            targets = cctl + 1;
        }
        assert(r300_us_num_targets(&st) == targets);

        const char *err = NULL;
        char *msl = translate(&st, &err);
        if (past) {
            assert(!msl && err);
            continue;
        }
        assert(msl && !err);
        const char *p = msl;
        for (unsigned i = 0; i < len; i++) {
            unsigned got;
            p = strstr(p, "{ // alu: rgb ");
            assert(p);
            p += strlen("{ // alu: rgb ");
            assert(sscanf(p, "%x", &got) == 1);
            assert(got == ra[list[i]]);
        }
        assert(!strstr(p, "{ // alu:"));
        char line[64];
        snprintf(line, sizeof(line), "#define R300_WRITES_W %d\n", depth);
        assert(strstr(msl, line));
        for (unsigned k = 0; k < 4; k++) {
            int src = cctl && k <= cctl ? 0 :
                      (written >> k) & 1 || k == 0 ? (int)k : -1;
            snprintf(line, sizeof(line), "// target %u", k);
            const char *at = strstr(msl, line);
            assert(!!at == (k < targets));
            if (!at) {
                continue;
            }
            if (src < 0) {
                snprintf(line, sizeof(line), "o.c%u = fb%u;      // target %u",
                         k, k, k);
                assert(strstr(msl, line));
            } else {
                unsigned got;
                assert(sscanf(at + strlen(line),
                              "\n        float4 s = oc[%u]", &got) == 1);
                assert(got == (unsigned)src);
            }
        }
        free(msl);
    }
}

/* sign, 7 bits of exponent biased by 63, 16 of mantissa; no infinity */
static void float24(void)
{
    assert(r300_float24(0) == 0 && !signbit(r300_float24(0)));
    assert(r300_float24(0x800000) == 0 && signbit(r300_float24(0x800000)));
    assert(r300_float24(0x3F0000) == 1.0f);
    assert(r300_float24(0xBF0000) == -1.0f);
    assert(r300_float24(0x408000) == 3.0f);
    assert(r300_float24(0xC04000) == -2.5f);
    assert(r300_float24(0x000001) == ldexpf(1 + 1 / 65536.0f, -63));
    assert(r300_float24(0x010000) == ldexpf(1, -62));
    assert(r300_float24(0x7F0000) == ldexpf(1, 64));
}

int main(void)
{
    float24();
    instructions();
    programs();
    puts("fragment shader against the reference: PASS");
    return 0;
}
