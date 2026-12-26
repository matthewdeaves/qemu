/*
 * Runs the vertex shader text r300_pvs_to_msl() writes: the small part of
 * MSL that the translator uses, one float4 or scalar at a time.  Anything
 * outside it stops the test.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PVS_MSL_EVAL_H
#define PVS_MSL_EVAL_H

#include <ctype.h>

typedef struct {
    float v[4];
    int n;                      /* 1 or 4 */
} Val;

typedef struct {
    char name[8];
    Val val;
} Var;

typedef struct {
    const char *p;
    const float (*in)[4];
    uint32_t in_used;
    const float (*consts)[4];
    int max_const;
    Var var[200];
    int vars;
} Msl;

static void msl_fail(const Msl *m, const char *why)
{
    fprintf(stderr, "MSL: %s at \"%.60s\"\n", why, m->p);
    abort();
}

static void msl_space(Msl *m)
{
    while (isspace((unsigned char)*m->p)) {
        m->p++;
    }
}

static bool msl_eat(Msl *m, const char *s)
{
    msl_space(m);
    if (strncmp(m->p, s, strlen(s))) {
        return false;
    }
    m->p += strlen(s);
    return true;
}

static void msl_need(Msl *m, const char *s)
{
    if (!msl_eat(m, s)) {
        msl_fail(m, s);
    }
}

static void msl_word(Msl *m, char *out, size_t size)
{
    size_t n = 0;

    msl_space(m);
    while (isalnum((unsigned char)*m->p) || *m->p == '_') {
        if (n + 1 >= size) {
            msl_fail(m, "long name");
        }
        out[n++] = *m->p++;
    }
    out[n] = 0;
    if (!n) {
        msl_fail(m, "name expected");
    }
}

static Val msl_scalar(float x)
{
    Val r = { { x, x, x, x }, 1 };
    return r;
}

static Var *msl_find(Msl *m, const char *name)
{
    for (int i = 0; i < m->vars; i++) {
        if (!strcmp(m->var[i].name, name)) {
            return &m->var[i];
        }
    }
    return NULL;
}

static int msl_component(Msl *m)
{
    const char *at = *m->p ? strchr("xyzw", *m->p) : NULL;

    if (!at) {
        msl_fail(m, "component");
    }
    m->p++;
    return at - "xyzw";
}

static Val msl_expr(Msl *m);

static float msl_pow_ff(float b, float e)
{
    if (b == 0.0f) {
        return e < 0.0f ? INFINITY : 0.0f;
    }
    if (e == 0.0f) {
        return 1.0f;
    }
    return b < 0.0f ? -powf(-b, e) : powf(b, e);
}

static Val msl_call(Msl *m, const char *f)
{
    Val a[4], r = { { 0 }, 1 };
    int n = 0;

    if (!strcmp(f, "pvs_c")) {
        char vs[8];

        msl_word(m, vs, sizeof(vs));
        msl_need(m, ".c,");
        int k = (int)msl_expr(m).v[0];
        msl_need(m, ")");
        r.n = 4;
        if (k >= 0 && k <= m->max_const) {
            memcpy(r.v, m->consts[k], 16);
        }
        return r;
    }
    do {
        if (n == 4) {
            msl_fail(m, "arguments");
        }
        a[n++] = msl_expr(m);
    } while (msl_eat(m, ","));
    msl_need(m, ")");

    if (!strcmp(f, "float4") || !strcmp(f, "int4")) {
        r.n = 4;
        for (int i = 0; i < 4; i++) {
            r.v[i] = n == 1 ? a[0].v[i] : a[i].v[0];
        }
        if (n != 1 && n != 4) {
            msl_fail(m, "constructor");
        }
        return r;
    }
    if (!strcmp(f, "dot")) {
        float s = 0;

        for (int i = 0; i < 4; i++) {
            s += a[0].v[i] * a[1].v[i];
        }
        return msl_scalar(s);
    }
    if (!strcmp(f, "pvs_log_dx")) {
        float x = a[0].v[0];
        int e;

        r.n = 4;
        r.v[0] = r.v[2] = -3.40282347e38f;
        r.v[1] = r.v[3] = 1.0f;
        if (x != 0.0f) {
            float mant = frexpf(fabsf(x), &e);
            r.v[0] = e - 1;
            r.v[1] = mant * 2.0f;
            r.v[2] = log2f(fabsf(x));
        }
        return r;
    }
    r.n = a[0].n;
    for (int i = 0; i < 4; i++) {
        float x = a[0].v[i], y = n > 1 ? a[1].v[i] : 0;
        float z = n > 2 ? a[2].v[i] : 0;

        if (!strcmp(f, "float")) {
            r.v[i] = x;
        } else if (!strcmp(f, "int")) {
            r.v[i] = (int)x;
        } else if (!strcmp(f, "exp2")) {
            r.v[i] = exp2f(x);
        } else if (!strcmp(f, "exp")) {
            r.v[i] = expf(x);
        } else if (!strcmp(f, "floor")) {
            r.v[i] = floorf(x);
        } else if (!strcmp(f, "abs")) {
            r.v[i] = fabsf(x);
        } else if (!strcmp(f, "rsqrt")) {
            r.v[i] = 1.0f / sqrtf(x);
        } else if (!strcmp(f, "sin")) {
            r.v[i] = sinf(x);
        } else if (!strcmp(f, "cos")) {
            r.v[i] = cosf(x);
        } else if (!strcmp(f, "log2")) {
            r.v[i] = log2f(x);
        } else if (!strcmp(f, "max")) {
            r.v[i] = fmaxf(x, y);
        } else if (!strcmp(f, "min")) {
            r.v[i] = fminf(x, y);
        } else if (!strcmp(f, "clamp")) {
            r.v[i] = fminf(fmaxf(x, y), z);
        } else if (!strcmp(f, "select")) {
            r.v[i] = z != 0 ? y : x;
        } else if (!strcmp(f, "pvs_pow_ff")) {
            r.v[i] = msl_pow_ff(x, y);
        } else {
            msl_fail(m, f);
        }
    }
    return r;
}

static Val msl_primary(Msl *m)
{
    char name[24];
    Val r;

    msl_space(m);
    if (msl_eat(m, "(")) {
        r = msl_expr(m);
        msl_need(m, ")");
    } else if (isdigit((unsigned char)*m->p)) {
        float x;
        int used;

        if (sscanf(m->p, "%f%n", &x, &used) != 1) {
            msl_fail(m, "number");
        }
        m->p += used;
        msl_eat(m, "f");
        r = msl_scalar(x);
    } else {
        msl_word(m, name, sizeof(name));
        if (!strcmp(name, "PVS_FLT_MAX")) {
            r = msl_scalar(3.40282347e38f);
        } else if (!strcmp(name, "vs")) {
            msl_need(m, ".c[");
            int k = (int)msl_expr(m).v[0];
            msl_need(m, "]");
            if (k < 0 || k > m->max_const) {
                msl_fail(m, "constant outside the program's");
            }
            memcpy(r.v, m->consts[k], 16);
            r.n = 4;
        } else if (msl_eat(m, "(")) {
            r = msl_call(m, name);
        } else if (msl_find(m, name)) {
            r = msl_find(m, name)->val;
        } else if (name[0] == 'i' && isdigit((unsigned char)name[1])) {
            unsigned k = atoi(name + 1);

            if (k >= 32 || !(m->in_used >> k & 1)) {
                msl_fail(m, "input not named in in_used");
            }
            memcpy(r.v, m->in[k], 16);
            r.n = 4;
        } else {
            msl_fail(m, "unknown name");
        }
    }
    for (;;) {
        if (msl_eat(m, ".")) {
            r = msl_scalar(r.v[msl_component(m)]);
        } else if (msl_eat(m, "[")) {
            int k = (int)msl_expr(m).v[0];
            msl_need(m, "]");
            r = msl_scalar(r.v[k & 3]);
        } else {
            return r;
        }
    }
}

static Val msl_unary(Msl *m)
{
    if (msl_eat(m, "-")) {
        Val r = msl_unary(m);

        for (int i = 0; i < 4; i++) {
            r.v[i] = -r.v[i];
        }
        return r;
    }
    return msl_primary(m);
}

static Val msl_binary(Msl *m, int level)
{
    static const char *const ops[3][6] = {
        { "==", "!=", ">=", "<=", ">", "<" }, { "+", "-" }, { "*", "/" },
    };
    Val a = level == 2 ? msl_unary(m) : msl_binary(m, level + 1);

    for (;;) {
        const char *op = NULL;

        for (int k = 0; k < 6 && !op; k++) {
            if (ops[level][k] && msl_eat(m, ops[level][k])) {
                op = ops[level][k];
            }
        }
        if (!op) {
            return a;
        }
        Val b = level == 2 ? msl_unary(m) : msl_binary(m, level + 1);

        for (int i = 0; i < 4; i++) {
            float x = a.v[i], y = b.v[i];

            a.v[i] = !strcmp(op, "==") ? x == y : !strcmp(op, "!=") ? x != y :
                     !strcmp(op, ">=") ? x >= y : !strcmp(op, "<=") ? x <= y :
                     !strcmp(op, ">") ? x > y : !strcmp(op, "<") ? x < y :
                     *op == '+' ? x + y : *op == '-' ? x - y :
                     *op == '*' ? x * y : x / y;
        }
        a.n = a.n > b.n ? a.n : b.n;
    }
}

static Val msl_expr(Msl *m)
{
    Val c = msl_binary(m, 0);

    if (!msl_eat(m, "?")) {
        return c;
    }
    Val a = msl_expr(m);
    msl_need(m, ":");
    Val b = msl_expr(m);
    for (int i = 0; i < 4; i++) {
        a.v[i] = c.v[i] != 0 ? a.v[i] : b.v[i];
    }
    a.n = a.n > b.n ? a.n : b.n;
    return a;
}

static void msl_statement(Msl *m)
{
    char name[24];

    msl_word(m, name, sizeof(name));
    if (!strcmp(name, "float4") || !strcmp(name, "int4")) {
        do {
            if (m->vars == 200) {
                msl_fail(m, "too many variables");
            }
            Var *v = &m->var[m->vars];
            msl_word(m, v->name, sizeof(v->name));
            if (msl_find(m, v->name)) {
                msl_fail(m, "declared twice");
            }
            v->val = msl_scalar(0);
            v->val.n = 4;
            if (msl_eat(m, "=")) {
                v->val = msl_expr(m);
                v->val.n = 4;
            }
            m->vars++;
        } while (msl_eat(m, ","));
    } else {
        Var *v = msl_find(m, name);
        int at = -1;

        if (!v) {
            msl_fail(m, "assignment to an undeclared name");
        }
        if (msl_eat(m, ".")) {
            at = msl_component(m);
        } else if (msl_eat(m, "[")) {
            at = (int)msl_expr(m).v[0] & 3;
            msl_need(m, "]");
        }
        msl_need(m, "=");
        Val r = msl_expr(m);
        if (at < 0) {
            memcpy(v->val.v, r.v, 16);
        } else {
            v->val.v[at] = r.v[0];
        }
    }
    msl_need(m, ";");
}

/* Runs the text for one vertex; an output it never declares is an error. */
static void msl_run(Msl *m, const char *text, float out[32][4])
{
    m->p = text;
    m->vars = 0;
    for (msl_space(m); *m->p; msl_space(m)) {
        msl_statement(m);
    }
    for (int i = 0; i < 32; i++) {
        char name[8];

        snprintf(name, sizeof(name), "o%d", i);
        if (!msl_find(m, name)) {
            msl_fail(m, "output not declared");
        }
        memcpy(out[i], msl_find(m, name)->val.v, 16);
    }
}

#endif
