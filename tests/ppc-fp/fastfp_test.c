/*
 * target/ppc/fastfp.h against the host's own exception flags.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Whenever the fast path takes a case, its result must be the IEEE one, its
 * "inexact" must be the host's FE_INEXACT, and the operation must raise none
 * of the other exceptions.  Plain C: cc -O2 -I../../target/ppc fastfp_test.c
 * -lm (also run under QEMU by run.py, which compares with softfloat).
 */
#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>

#include "fastfp.h"

static uint64_t seed = 0x243f6a8885a308d3ULL;

static uint64_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}

static const uint64_t special[] = {
    0x0000000000000000ULL, 0x8000000000000000ULL, 0x3ff0000000000000ULL,
    0xbff0000000000000ULL, 0x4008000000000000ULL, 0x3fd5555555555555ULL,
    0x3ff0000000000001ULL, 0x3fefffffffffffffULL, 0x7fefffffffffffffULL,
    0x0010000000000000ULL, 0x000fffffffffffffULL, 0x0000000000000001ULL,
    0x7ff0000000000000ULL, 0xfff0000000000000ULL, 0x7ff8000000000000ULL,
    0x7ff0000000000001ULL, 0x47efffffe0000000ULL, 0x3810000000000000ULL,
    0x380fffffc0000000ULL, 0x36a0000000000000ULL, 0x3810000020000000ULL,
    0x3ff0000020000000ULL, 0x3fb999999999999aULL, 0x3fb99999a0000000ULL,
    0x4340000000000000ULL, 0x3ca0000000000000ULL, 0x7e70000000000000ULL,
    0x0170000000000000ULL, 0x5ff0000000000000ULL, 0x1ff0000000000000ULL,
};
#define NSPECIAL (sizeof(special) / sizeof(special[0]))

static uint64_t operand(unsigned kind)
{
    static const unsigned edge[] = {
        1, 52, 110, 123, 124, 875, 896, 897, 898, 1023, 1149, 1150, 1151,
        1922, 2023, 2045, 2046,
    };
    uint64_t v = rnd(), keep = v & 0x800fffffffffffffULL;
    uint32_t r = (uint32_t)rnd();

    switch (kind) {
    case 0:
        return v;
    case 1:
        return keep | (uint64_t)(1023 - 20 + r % 41) << 52;
    case 2:
        return ppc_ff_u((float)ppc_ff_d(keep | (uint64_t)(1023 - 20 + r % 41)
                                        << 52));
    case 3:
        return (v & 0xfff0000000000000ULL) % 0x0040000000000000ULL +
               0x3fc0000000000000ULL + ((uint64_t)(r & 7) << 49);
    case 4:
        return keep | (uint64_t)(edge[r % (sizeof(edge) / sizeof(edge[0]))] +
                                 (r >> 8 & 1)) << 52;
    case 5:
        return ppc_ff_u((float)ppc_ff_d(keep | (uint64_t)
                        ((r & 1 ? 870 : 1120) + (r >> 1) % 60) << 52));
    default:
        return special[r % NSPECIAL];
    }
}

/* the same operation on the host, with its flags */
static double reference(uint32_t op, double a, double b, double c, int *flags)
{
    /* volatile: the compiler must not work these out itself */
    volatile double x = a, y = b, z = c, d;
    volatile float fx, fy, fz, f;    /* volatile: the same */
    bool fused = op >= PPC_FF_MADD;
    int kind = fused ? (op - PPC_FF_MADD) >> 1 : 0;
    bool single = op & 1;

    if (fused && (kind & 1)) {
        z = -z;
    }
    fx = x;
    fy = y;
    fz = z;
    feclearexcept(FE_ALL_EXCEPT);
    if (fused) {
        /* a * c + b: y is c and z is b */
        if (single) {
            f = fmaf(fx, fy, fz);
            d = f;
        } else {
            d = fma(x, y, z);
        }
    } else if (single) {
        switch (op) {
        case PPC_FF_ADDS:
            f = fx + fy;
            break;
        case PPC_FF_SUBS:
            f = fx - fy;
            break;
        case PPC_FF_MULS:
            f = fx * fy;
            break;
        default:
            f = fx / fy;
            break;
        }
        d = f;
    } else {
        switch (op) {
        case PPC_FF_ADD:
            d = x + y;
            break;
        case PPC_FF_SUB:
            d = x - y;
            break;
        case PPC_FF_MUL:
            d = x * y;
            break;
        default:
            d = x / y;
            break;
        }
    }
    *flags = fetestexcept(FE_ALL_EXCEPT);
    return fused && (kind & 2) ? -d : d;
}

int main(int argc, char **argv)
{
    static const uint32_t ops[] = {
        PPC_FF_ADD, PPC_FF_ADDS, PPC_FF_SUB, PPC_FF_SUBS, PPC_FF_MUL,
        PPC_FF_MULS, PPC_FF_DIV, PPC_FF_DIVS, PPC_FF_MADD, PPC_FF_MADDS,
        PPC_FF_MSUB, PPC_FF_MSUBS, PPC_FF_NMADD, PPC_FF_NMADDS,
        PPC_FF_NMSUB, PPC_FF_NMSUBS,
    };
    unsigned long taken[16] = { 0 }, inexact_seen[16] = { 0 }, bad = 0;
    /* Fewer cases may be asked for: tests/mutants.py runs this often. */
    unsigned long cases = argc > 1 ? strtoul(argv[1], NULL, 0) : 2000000;

    for (unsigned long i = 0; i < cases; i++) {
        uint64_t a, b, c;

        if (i < NSPECIAL * NSPECIAL * NSPECIAL) {
            a = special[i % NSPECIAL];
            c = special[i / NSPECIAL % NSPECIAL];
            b = special[i / NSPECIAL / NSPECIAL];
        } else {
            unsigned kind = rnd() % 7;
            a = operand(kind);
            b = operand(rnd() & 3 ? kind : rnd() % 7);
            c = operand(rnd() & 3 ? kind : rnd() % 7);
            if (!(rnd() & 7)) {
                /* the addend cancels the product, or misses by a few ulps */
                b = ppc_ff_u(ppc_ff_d(a) * ppc_ff_d(c));
                b ^= (rnd() & 1) << 63;
                b ^= rnd() % 4;
            }
        }
        for (unsigned n = 0; n < 16; n++) {
            uint32_t op = ops[n];
            bool fused = op >= PPC_FF_MADD, inexact = false;
            uint64_t ret = 0, want;
            int flags;

            if (!(fused ? ppc_fastfp_acb(op, a, c, b, &ret, &inexact)
                        : ppc_fastfp_ab(op, a, b, &ret, &inexact))) {
                continue;
            }
            /* without the inexact test the answer must be the same */
            uint64_t alone = 0;
            if (!(fused ? ppc_fastfp_acb(op, a, c, b, &alone, NULL)
                        : ppc_fastfp_ab(op, a, b, &alone, NULL)) ||
                alone != ret) {
                if (bad++ < 8) {
                    printf("op %u: NULL inexact changes the answer\n", op);
                }
            }
            want = ppc_ff_u(reference(op, ppc_ff_d(a),
                                      ppc_ff_d(fused ? c : b),
                                      ppc_ff_d(b), &flags));
            taken[n]++;
            inexact_seen[n] += inexact;
            if (ret != want || inexact != !!(flags & FE_INEXACT) ||
                (flags & (FE_UNDERFLOW | FE_OVERFLOW | FE_INVALID |
                          FE_DIVBYZERO))) {
                if (bad++ < 8) {
                    printf("op %u a=%016llx c=%016llx b=%016llx: %016llx "
                           "inexact %d, host %016llx flags 0x%x\n", op,
                           (unsigned long long)a, (unsigned long long)c,
                           (unsigned long long)b, (unsigned long long)ret,
                           inexact, (unsigned long long)want, flags);
                }
            }
        }
    }
    for (unsigned n = 0; n < 16; n++) {
        /* a path that takes nothing, or never says inexact, tests nothing */
        if (taken[n] < cases / 20 || inexact_seen[n] < cases / 200 ||
            inexact_seen[n] == taken[n]) {
            printf("op %u: only %lu taken, %lu inexact\n", ops[n], taken[n],
                   inexact_seen[n]);
            bad++;
        }
    }
    printf("%lu failures\n", bad);
    return bad != 0;
}
