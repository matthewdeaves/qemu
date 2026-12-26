/*
 * The host FPU path of the PowerPC A-form arithmetic instructions: which
 * operation, and whether the host's answer can be used as it stands.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Plain C with no QEMU types, so that it can be tested on its own
 * (tests/ppc-fp/fastfp_test.c).
 *
 * Valid when the guest rounds to nearest with no FP exception enabled and NI
 * off; the caller checks that.  The functions return false when the
 * instruction has to go to softfloat: a NaN, an infinity, a result that is or
 * might have been tiny, or a single-precision operand that is not an exact
 * single.  Those are the cases that set OX, UX, ZX or a VX bit.  When they
 * return true, the only FPSCR news besides FPRF is whether the result is
 * inexact (FI, and with it XX and FX), worked out from the rounding error of
 * the operation itself (error-free transformations) rather than from the host's
 * exception flags, which are slow to clear and read.
 *
 * inexact may be NULL: then only the result is worked out, and the same call
 * with the same arguments can be made later to learn whether it was inexact.
 */
#ifndef PPC_FASTFP_H
#define PPC_FASTFP_H

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* shared by the translator and the helpers */
enum {
    PPC_FF_ADD, PPC_FF_ADDS, PPC_FF_SUB, PPC_FF_SUBS,
    PPC_FF_MUL, PPC_FF_MULS, PPC_FF_DIV, PPC_FF_DIVS,
    PPC_FF_MADD = 16, PPC_FF_MADDS, PPC_FF_MSUB, PPC_FF_MSUBS,
    PPC_FF_NMADD, PPC_FF_NMADDS, PPC_FF_NMSUB, PPC_FF_NMSUBS,
};

/*
 * Between these a double result and every intermediate of its error term are
 * far from underflow and overflow.  Anything outside is rare, and softfloat
 * does it.
 */
#define PPC_FF_TINY 0x1p-900
#define PPC_FF_HUGE 0x1p1000

static inline double ppc_ff_d(uint64_t v)
{
    double d;
    memcpy(&d, &v, 8);
    return d;
}

static inline uint64_t ppc_ff_u(double d)
{
    uint64_t v;
    memcpy(&v, &d, 8);
    return v;
}

/* false for a NaN */
static inline bool ppc_ff_is_single(double d)
{
    return (double)(float)d == d;
}

static inline bool ppc_ff_in_range(double r)
{
    return fabs(r) >= PPC_FF_TINY && fabs(r) <= PPC_FF_HUGE;
}

/* strictly above FLT_MIN: PowerPC calls a result tiny before rounding it */
static inline bool ppc_ff_in_range_single(double r)
{
    return fabs(r) > FLT_MIN && fabs(r) <= FLT_MAX;
}

/* a + b == s + the return value, exactly (Knuth) */
static inline double ppc_ff_sum_error(double a, double b, double s)
{
    double bb = s - a;

    return (a - (s - bb)) + (b - bb);
}

/* fadd, fsub, fmul, fdiv and their single forms */
static inline __attribute__((always_inline))
bool ppc_fastfp_ab(uint32_t op, uint64_t a, uint64_t b,
                   uint64_t *ret, bool *inexact)
{
    double x = ppc_ff_d(a), y = ppc_ff_d(b), r;
    bool single = op & 1;

    if (single && !(ppc_ff_is_single(x) && ppc_ff_is_single(y))) {
        return false;
    }
    switch (op) {
    case PPC_FF_ADD:
        r = x + y;
        break;
    case PPC_FF_SUB:
        r = x - y;
        break;
    case PPC_FF_MUL:
        r = x * y;
        break;
    case PPC_FF_DIV:
        r = x / y;
        break;
    case PPC_FF_ADDS:
        r = (float)x + (float)y;
        break;
    case PPC_FF_SUBS:
        r = (float)x - (float)y;
        break;
    case PPC_FF_MULS:
        r = (float)x * (float)y;
        break;
    default:
        r = (float)x / (float)y;
        break;
    }
    *ret = ppc_ff_u(r);
    if (r == 0) {
        /* a zero that is exact; the others are underflows */
        if (inexact) {
            *inexact = false;
        }
        switch (op & ~1u) {
        case PPC_FF_ADD:
        case PPC_FF_SUB:
            return true;
        case PPC_FF_MUL:
            return x == 0 || y == 0;
        default:
            return x == 0 || isinf(y);
        }
    }
    if (!(single ? ppc_ff_in_range_single(r) : ppc_ff_in_range(r))) {
        return false;
    }
    switch (op & ~1u) {
    case PPC_FF_ADD:
    case PPC_FF_SUB: {
        double z = (op & ~1u) == PPC_FF_SUB ? -y : y;
        double s = x + z;

        if (inexact) {
            *inexact = ppc_ff_sum_error(x, z, s) != 0 || s != r;
        }
        break;
    }
    case PPC_FF_MUL:
        /* the product of two singles is exact in double */
        if (inexact) {
            *inexact = single ? x * y != r : fma(x, y, -r) != 0;
        }
        break;
    default:
        /* the remainder of a tiny dividend could itself underflow */
        if (!single && fabs(x) < PPC_FF_TINY) {
            return false;
        }
        if (inexact) {
            *inexact = single ? r * y != x : fma(r, y, -x) != 0;
        }
        break;
    }
    return true;
}

/* fmadd, fmsub, fnmadd, fnmsub and their single forms: +-(a * c +- b) */
static inline __attribute__((always_inline))
bool ppc_fastfp_acb(uint32_t op, uint64_t a, uint64_t c,
                    uint64_t b, uint64_t *ret, bool *inexact)
{
    double x = ppc_ff_d(a), y = ppc_ff_d(c), z = ppc_ff_d(b), r, p;
    int kind = (op - PPC_FF_MADD) >> 1;
    bool single = (op - PPC_FF_MADD) & 1;

    if (kind & 1) {
        z = -z;                                  /* msub, nmsub */
    }
    if (single) {
        double s;

        if (!(ppc_ff_is_single(x) && ppc_ff_is_single(y) &&
              ppc_ff_is_single(z))) {
            return false;
        }
        r = fmaf((float)x, (float)y, (float)z);
        p = x * y;                               /* exact */
        s = p + z;
        if (r == 0) {
            if (s != 0) {
                return false;                    /* underflow */
            }
            if (inexact) {
                *inexact = false;
            }
        } else {
            if (!ppc_ff_in_range_single(r)) {
                return false;
            }
            if (inexact) {
                *inexact = ppc_ff_sum_error(p, z, s) != 0 || s != r;
            }
        }
    } else {
        r = fma(x, y, z);
        if (r == 0) {
            /* exact if nothing was multiplied; otherwise let softfloat see */
            if (x != 0 && y != 0) {
                return false;
            }
            if (inexact) {
                *inexact = false;
            }
        } else {
            if (!ppc_ff_in_range(r)) {
                return false;
            }
            if (x == 0 || y == 0) {
                if (inexact) {
                    *inexact = false;            /* r is z */
                }
            } else {
                /*
                 * Boldo and Muller, "Exact and approximated error of the FMA".
                 * p goes through a volatile so that no compiler folds the
                 * multiplication into the additions below.
                 */
                double p_err, a1, a2, b1, b2;

                /* volatile: the product is rounded before the sum */
                volatile double product = x * y;

                p = product;
                if (!ppc_ff_in_range(p)) {
                    return false;
                }
                if (inexact) {
                    p_err = fma(x, y, -p);
                    a1 = z + p_err;
                    a2 = ppc_ff_sum_error(z, p_err, a1);
                    b1 = p + a1;
                    b2 = ppc_ff_sum_error(p, a1, b1);
                    *inexact = ((b1 - r) + b2) + a2 != 0;
                }
            }
        }
    }
    if (kind & 2) {
        r = -r;                                  /* nmadd, nmsub */
    }
    *ret = ppc_ff_u(r);
    return true;
}

#endif
