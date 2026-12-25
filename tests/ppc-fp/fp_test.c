/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Scalar FP, lfs/stfs and lmw/stmw under QEMU, run by run.py.
 *
 * Arithmetic: every A-form operation over special, random and boundary
 * operands, from two FPSCR states.  Result and FPSCR of each case are written
 * to memory; run.py runs the image with the host fast path and again with
 * PPCMAC_STRICT_FP=1 (softfloat) and the two dumps must be identical.
 *
 * Sequences: operations one after another with nothing in between, and at
 * random places something that looks at FPSCR (mffs, mcrfs, a record form) or
 * changes it (mtfsb0/1, mtfsf, mtfsfi).  The fast path leaves FI unworked
 * until one of these, so the single cases above cannot see it.
 *
 * lfs/stfs and lmw/stmw: checked here, against the architecture's DOUBLE and
 * SINGLE conversions written in integers, and against single word accesses.
 */
typedef unsigned int u32;
typedef unsigned long long u64;

/*
 * magic, lfs, stfs, lmw, stmw, a count that goes up while at work, failures
 * of exceptions()
 */
#define STATUS   ((volatile u32 *)0x00010000)
#define BEAT     STATUS[5]
#define BENCH    ((volatile u32 *)0x00010100)
#define RECORDS  ((u32 *)0x01000000)           /* result hi, lo, FPSCR */
#define CASES    40000                         /* per operation and state */
#define SEQ      ((u32 *)0x02000000)
    /* result hi, lo, what was seen */
#define STEPS    400000
#define MAGIC    0x46505431                    /* "FPT1" */

static u64 seed = 0x243f6a8885a308d3ULL;
static u32 src[40], dst[40];

static u64 rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}

/* DOUBLE(word) of the architecture: what lfs must put in the register */
static u64 to_double(u32 w)
{
    u64 sign = (u64)(w >> 31) << 63;
    u32 exp = (w >> 23) & 0xff, frac = w & 0x7fffff;

    if (exp == 0xff) {
        return sign | (0x7ffULL << 52) | ((u64)frac << 29);
    }
    if (exp == 0) {
        int e = 1023 - 126;
        if (!frac) {
            return sign;
        }
        while (!(frac & 0x800000)) {
            frac <<= 1;
            e--;
        }
        return sign | ((u64)e << 52) | ((u64)(frac & 0x7fffff) << 29);
    }
    return sign | ((u64)(exp - 127 + 1023) << 52) | ((u64)frac << 29);
}

/* SINGLE(double) of the architecture: what stfs must store */
static u32 to_single(u64 d)
{
    u32 exp = (d >> 52) & 0x7ff;
    u32 sign = (u32)(d >> 63) << 31;

    if (exp > 896) {
        return ((u32)(d >> 62) << 30) | ((u32)(d >> 29) & 0x3fffffff);
    }
    if (exp >= 874) {
        u64 frac = (1ULL << 52) | (d & 0x000fffffffffffffULL);
        return sign | (u32)(frac >> (896 + 30 - exp));
    }
    return sign;    /* architecturally undefined below 874; QEMU gives zero */
}

static const u64 special[] = {
    0x0000000000000000ULL, 0x8000000000000000ULL,   /* zeros */
    0x3ff0000000000000ULL, 0xbff0000000000000ULL,   /* 1, -1 */
    0x4008000000000000ULL, 0x3fd5555555555555ULL,   /* 3, 1/3 */
    0x3ff0000000000001ULL, 0x3fefffffffffffffULL,   /* 1 +- an ulp */
    0x7fefffffffffffffULL, 0xffefffffffffffffULL,   /* largest */
    0x0010000000000000ULL, 0x8010000000000000ULL,   /* smallest normal */
    0x000fffffffffffffULL, 0x0000000000000001ULL,   /* denormals */
    0x7ff0000000000000ULL, 0xfff0000000000000ULL,   /* infinities */
    0x7ff8000000000000ULL, 0x7ff0000000000001ULL,   /* QNaN, SNaN */
    0x47efffffe0000000ULL, 0x3810000000000000ULL,   /* FLT_MAX, FLT_MIN */
    0x380fffffc0000000ULL, 0x36a0000000000000ULL,   /* float denormals */
    0x3810000020000000ULL, 0x3ff0000020000000ULL,   /* FLT_MIN+, 1+2^-23 */
    0x3fb999999999999aULL, 0x3fb99999a0000000ULL,   /* 0.1, 0.1f */
    0x4340000000000000ULL, 0x3ca0000000000000ULL,   /* 2^53, 2^-53 */
    0x7e70000000000000ULL, 0x0170000000000000ULL,   /* 2^1000, 2^-1000 */
    0x5ff0000000000000ULL, 0x1ff0000000000000ULL,   /* 2^512, 2^-512 */
};
#define NSPECIAL (sizeof(special) / sizeof(special[0]))

static u64 with_exp(u64 v, u32 exp)
{
    return (v & 0x800fffffffffffffULL) | ((u64)exp << 52);
}

static u64 operand(u32 kind)
{
    static const u32 edge[] = {
        1, 2, 52, 110, 122, 123, 124, 875, 896, 897, 898, 1023, 1149, 1150,
        1151, 1922, 2023, 2044, 2045, 2046,
    };
    u64 v = rnd();
    u32 r = (u32)rnd();

    switch (kind) {
    case 0:
        return v;
    case 1:                             /* ordinary doubles */
        return with_exp(v, 1023 - 20 + r % 41);
    case 2:                             /* ordinary singles */
        return to_double(((u32)v & 0x807fffff) | ((127 - 20 + r % 41) << 23));
    case 3:                             /* few bits: exact results */
        return with_exp(v & 0xfff0000000000000ULL, 1023 - 4 + r % 9) |
               ((u64)(r >> 16 & 7) << 49);
    case 4:                             /* near a limit */
        return with_exp(v, edge[r % (sizeof(edge) / sizeof(edge[0]))] +
                        (r >> 8 & 1));
    case 5:                             /* singles near their limits */
        return to_double(((u32)v & 0x807fffff) |
                         (((r & 1) ? 1 + (r >> 1) % 70 :
                           185 + (r >> 1) % 70) << 23));
    default:
        return special[r % NSPECIAL];
    }
}

/* one operation from a given FPSCR; the record gets result and FPSCR */
#define OP(name, insn)                                                       \
static void name(const u64 *a, const u64 *c, const u64 *b,                  \
                 const u64 *state, u32 *rec)                                 \
{                                                                            \
    u64 r, s;                                                                \
    __asm__ volatile("lfd 0,%5\n mtfsf 255,0\n"                             \
                     "lfd 1,%2\n lfd 2,%3\n lfd 3,%4\n"                     \
                     insn "\n"                                               \
                     "stfd 4,%0\n mffs 5\n stfd 5,%1\n"                     \
                     : "=m"(r), "=m"(s)                                      \
                     : "m"(*a), "m"(*c), "m"(*b), "m"(*state)                \
                     : "fr0", "fr1", "fr2", "fr3", "fr4", "fr5");            \
    rec[0] = r >> 32;                                                        \
    rec[1] = (u32)r;                                                         \
    rec[2] = (u32)s;                                                         \
}

OP(op_fadd, "fadd 4,1,3")       OP(op_fadds, "fadds 4,1,3")
OP(op_fsub, "fsub 4,1,3")       OP(op_fsubs, "fsubs 4,1,3")
OP(op_fmul, "fmul 4,1,2")       OP(op_fmuls, "fmuls 4,1,2")
OP(op_fdiv, "fdiv 4,1,3")       OP(op_fdivs, "fdivs 4,1,3")
OP(op_fmadd, "fmadd 4,1,2,3")   OP(op_fmadds, "fmadds 4,1,2,3")
OP(op_fmsub, "fmsub 4,1,2,3")   OP(op_fmsubs, "fmsubs 4,1,2,3")
OP(op_fnmadd, "fnmadd 4,1,2,3") OP(op_fnmadds, "fnmadds 4,1,2,3")
OP(op_fnmsub, "fnmsub 4,1,2,3") OP(op_fnmsubs, "fnmsubs 4,1,2,3")

typedef void (*op_fn)(const u64 *, const u64 *, const u64 *, const u64 *,
                      u32 *);

static const op_fn ops[16] = {
    op_fadd, op_fadds, op_fsub, op_fsubs, op_fmul, op_fmuls, op_fdiv, op_fdivs,
    op_fmadd, op_fmadds, op_fmsub, op_fmsubs,
    op_fnmadd, op_fnmadds, op_fnmsub, op_fnmsubs,
};

/* a*c rounded, as the addend that nearly (or exactly) cancels it */
static u64 product(u64 a, u64 c)
{
    u64 zero = 0;
    u32 rec[3];

    op_fmul(&a, &c, &zero, &zero, rec);
    return ((u64)rec[0] << 32) | rec[1];
}

static void arithmetic(void)
{
    /* cleared, and with XX, FI, FX and another FPRF already there */
    static const u64 state[2] = { 0, 0x82028000ULL };
    u32 *rec = RECORDS;

    for (u32 i = 0; i < CASES; i++) {
        u64 a, b, c;

        BEAT++;

        if (i < NSPECIAL * NSPECIAL) {
            a = special[i / NSPECIAL];
            b = special[i % NSPECIAL];
            c = special[(i * 7 + i / NSPECIAL) % NSPECIAL];
        } else {
            u32 kind = (u32)rnd() % 7;
            a = operand(kind);
            b = operand((rnd() & 3) ? kind : (u32)rnd() % 7);
            c = operand((rnd() & 3) ? kind : (u32)rnd() % 7);
            if ((rnd() & 7) == 0) {
                /* the addend cancels the product, or misses by a few ulps */
                b = product(a, c) ^ ((rnd() & 1) << 63) ^ ((u32)rnd() % 4);
            }
        }
        for (u32 s = 0; s < 2; s++) {
            for (u32 op = 0; op < 16; op++) {
                ops[op](&a, &c, &b, &state[s], rec);
                rec += 3;
            }
        }
    }
}

/* one operation on whatever FPSCR holds; CR1 too for a record form */
#define SOP(name, insn)                                                      \
static void name(const u64 *a, const u64 *c, const u64 *b, u32 *rec)         \
{                                                                            \
    u64 r;                                                                   \
    u32 cr;                                                                  \
    __asm__ volatile("lfd 1,%2\n lfd 2,%3\n lfd 3,%4\n"                     \
                     insn "\n stfd 4,%0\n mfcr %1\n"                         \
                     : "=m"(r), "=r"(cr)                                     \
                     : "m"(*a), "m"(*c), "m"(*b)                             \
                     : "fr1", "fr2", "fr3", "fr4", "cr1");                   \
    rec[0] = r >> 32;                                                        \
    rec[1] = (u32)r;                                                         \
    rec[2] = cr & 0x0f000000;                                                \
}

SOP(s_fadd, "fadd 4,1,3")       SOP(s_fadds, "fadds 4,1,3")
SOP(s_fsub, "fsub 4,1,3")       SOP(s_fsubs, "fsubs 4,1,3")
SOP(s_fmul, "fmul 4,1,2")       SOP(s_fmuls, "fmuls 4,1,2")
SOP(s_fdiv, "fdiv 4,1,3")       SOP(s_fdivs, "fdivs 4,1,3")
SOP(s_fmadd, "fmadd 4,1,2,3")   SOP(s_fmadds, "fmadds 4,1,2,3")
SOP(s_fmsub, "fmsub 4,1,2,3")   SOP(s_fmsubs, "fmsubs 4,1,2,3")
SOP(s_fnmadd, "fnmadd 4,1,2,3") SOP(s_fnmadds, "fnmadds 4,1,2,3")
SOP(s_fnmsub, "fnmsub 4,1,2,3") SOP(s_fnmsubs, "fnmsubs 4,1,2,3")
SOP(s_rec, "fmadd. 4,1,2,3")    SOP(s_recs, "fdivs. 4,1,3")
SOP(s_frsp, "frsp 4,1")         /* not a fast path, but it writes FI */
SOP(s_fcmp, "fcmpu 1,1,3\n fmr 4,1")

typedef void (*seq_fn)(const u64 *, const u64 *, const u64 *, u32 *);

static const seq_fn seq_ops[] = {
    s_fadd, s_fadds, s_fsub, s_fsubs, s_fmul, s_fmuls, s_fdiv, s_fdivs,
    s_fmadd, s_fmadds, s_fmsub, s_fmsubs,
    s_fnmadd, s_fnmadds, s_fnmsub, s_fnmsubs,
    s_rec, s_recs, s_frsp, s_fcmp,
};
#define NSEQ (sizeof(seq_ops) / sizeof(seq_ops[0]))

static u32 mffs(void)
{
    u64 v;

    __asm__ volatile("mffs 5\n stfd 5,%0" : "=m"(v) : : "fr5");
    return (u32)v;
}

#define MCRFS(n)                                                             \
    case n:                                                                  \
        __asm__ volatile("mcrfs 7,%1\n mfcr %0" : "=r"(cr) : "i"(n) : "cr7");\
        break;

static u32 mcrfs(u32 field)
{
    u32 cr = 0;

    switch (field) {
    MCRFS(0) MCRFS(1) MCRFS(2) MCRFS(3) MCRFS(4) MCRFS(5)
    }
    return cr & 0xf;
}

static void set_fpscr(u32 v)
{
    u64 d = v;

    __asm__ volatile("lfd 0,%0\n mtfsf 255,0" : : "m"(d) : "fr0");
}

/* XX and FX are what put the fast path into its lazy state */
#define STICKY 0x82000000u

static void sequences(void)
{
    u32 *rec = SEQ;

    set_fpscr(0);
    for (u32 i = 0; i < STEPS; i++, rec += 3) {
        u32 what = (u32)rnd() % 32;
        u32 r = (u32)rnd();

        BEAT++;
        rec[0] = rec[1] = rec[2] = 0;
        switch (what) {
        case 0:
        case 1:
            rec[2] = mffs();
            break;
        case 2:
            rec[2] = mcrfs(r % 6);
            break;
        case 3:                             /* FX, XX, FI, OX, FR */
            switch (r % 5) {
            case 0:
                __asm__ volatile("mtfsb0 0");
                break;
            case 1:
                __asm__ volatile("mtfsb0 6");
                break;
            case 2:
                __asm__ volatile("mtfsb0 14");
                break;
            case 3:
                __asm__ volatile("mtfsb0 3");
                break;
            default:
                __asm__ volatile("mtfsb1 14");
                break;
            }
            break;
        case 4:                             /* any state, rounding and all */
            set_fpscr(r & ((r & 0x100) ? 0xffffffffu : 0xffffff00u));
            break;
        case 5:
        case 6:
            set_fpscr(STICKY | (r & 0x1f000));
            break;
        case 7:                             /* XX and FX without FI, mtfsfi */
            switch (r % 3) {
            case 0:
                __asm__ volatile("mtfsfi 0,8");
                break;
            case 1:
                __asm__ volatile("mtfsfi 1,2");
                break;
            default:
                __asm__ volatile("mtfsfi 7,0");
                break;
            }
            break;
        default: {
            u32 kind = (r >> 8 & 7) < 6 ? 1 + r % 3 : (r >> 16) % 7;
            u64 a = operand(kind), b = operand(kind), c = operand(kind);

            seq_ops[(r >> 20) % NSEQ](&a, &c, &b, rec);
            break;
        }
        }
    }
}

static u32 check_lfs(u32 w)
{
    u64 got;

    __asm__ volatile("lfs 1,%1\n stfd 1,%0" : "=m"(got) : "m"(w) : "fr1");
    return got != to_double(w);
}

static u32 check_stfs(u64 d)
{
    u32 got;

    __asm__ volatile("lfd 1,%1\n stfs 1,%0" : "=m"(got) : "m"(d) : "fr1");
    return got != to_single(d);
}

static void conversions(void)
{
    u32 lfs = 0, stfs = 0;

    for (u32 top = 0; top < 512; top++) {       /* sign and exponent */
        BEAT++;
        for (u32 n = 0; n < 512; n++) {
            u32 frac = n < 24 ? 1u << n : n < 26 ? (n - 24) * 0x7fffff
                                        : (u32)rnd() & 0x7fffff;
            lfs += check_lfs((top << 23) | (frac & 0x7fffff));
        }
    }
    for (u32 top = 0; top < 4096; top++) {
        BEAT++;
        for (u32 n = 0; n < 64; n++) {
            u64 frac = n < 52 ? 1ULL << n : n == 52 ? 0 : rnd();
            stfs += check_stfs(((u64)top << 52) |
                               (frac & 0x000fffffffffffffULL));
        }
    }
    STATUS[1] = lfs;
    STATUS[2] = stfs;
}

extern void (*const lmw_tab[])(const u32 *, u32 *);

static void multiple(void)
{
    u32 lmw = 0, stmw = 0;

    for (u32 pass = 0; pass < 64; pass++) {
        BEAT++;
        for (u32 d = 5; d < 32; d++) {
            u32 off = pass & 7, n = 32 - d;

            for (u32 k = 0; k < 2; k++) {
                for (u32 i = 0; i < 40; i++) {
                    src[i] = (u32)rnd();
                    dst[i] = 0xdeadbeef;
                }
                lmw_tab[(d - 5) * 2 + k](src + off, dst + off);
                for (u32 i = 0; i < 40; i++) {
                    u32 want = i >= off && i < off + n ? src[i] : 0xdeadbeef;
                    *(k ? &stmw : &lmw) += dst[i] != want;
                }
            }
        }
    }
    STATUS[3] = lmw;
    STATUS[4] = stmw;
}

/* One operation on frA = a, frC = c, frB = b, with frT holding SENTINEL. */
#define XOP(name, insn)                                                      \
static u64 name(u64 a, u64 c, u64 b, u32 *cr)                                \
{                                                                            \
    u64 r = SENTINEL;                                                        \
    u32 got;                                                                 \
    __asm__ volatile("lfd 1,%3\n lfd 2,%4\n lfd 3,%5\n lfd 4,%0\n"           \
                     insn "\n stfd 4,%0\n mfcr %1\n"                          \
                     : "+m"(r), "=r"(got), "=m"(*cr)                         \
                     : "m"(a), "m"(c), "m"(b)                                \
                     : "fr1", "fr2", "fr3", "fr4", "cr1");                   \
    *cr = (got >> 24) & 0xf;                                                 \
    return r;                                                                \
}

#define SENTINEL 0x0123456789abcdefULL

XOP(x_fadd, "fadd 4,1,3")           XOP(x_fmul, "fmul 4,1,2")
XOP(x_fdivs, "fdivs 4,1,3")         XOP(x_fmadd, "fmadd 4,1,2,3")
XOP(x_fadd_rc, "fadd. 4,1,3")

extern void skip_insn(void);        /* regs.S: counts in SPRG1 */

static u32 traps_taken(void)
{
    u32 n;

    __asm__ volatile("mfsprg %0,1" : "=r"(n));
    return n;
}

/*
 * An enabled overflow, underflow or inexact writes frT and then interrupts.
 * A record form sets CR1 from FX, FEX, VX and OX, also where the host FPU
 * could not do the whole operation.
 */
static void exceptions(void)
{
    static const u64 one = 0x3ff0000000000000ULL, tiny = 0x3970000000000000ULL,
                     huge = 0x7fe0000000000000ULL, least = 0x0010000000000000ULL,
                     third = 0x3fd5555555555555ULL, three = 0x4008000000000000ULL;
    static const struct {
        u64 (*op)(u64, u64, u64, u32 *);
        const u64 *a, *c, *b;
        u32 enable;
    } cases[] = {
        { x_fadd, &one, &one, &tiny, 0x08 },        /* XE */
        { x_fmul, &third, &third, &one, 0x08 },
        { x_fdivs, &one, &one, &three, 0x08 },
        { x_fmadd, &third, &third, &one, 0x08 },
        { x_fmul, &huge, &huge, &one, 0x40 },       /* OE */
        { x_fmul, &least, &third, &one, 0x20 },     /* UE */
        { x_fmadd, &huge, &huge, &one, 0x40 },
    };
    u32 bad = 0, cr, msr, handler = (u32)skip_insn;

    /* the program interrupt's vector: ba skip_insn */
    *(volatile u32 *)0x700 = 0x48000002 | (handler & 0x03fffffc);
    __asm__ volatile("dcbst 0,%0\n sync\n icbi 0,%0\n sync\n isync"
                     : : "r"(0x700) : "memory");
    __asm__ volatile("mtsprg 1,%0" : : "r"(0));
    __asm__ volatile("mfmsr %0" : "=r"(msr));
    __asm__ volatile("mtmsr %0\n isync" : : "r"(msr | 0x900));  /* FE0, FE1 */

    for (u32 i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        u32 before;

        set_fpscr(0);
        set_fpscr(cases[i].enable);
        before = traps_taken();
        bad += cases[i].op(*cases[i].a, *cases[i].c, *cases[i].b, &cr)
               == SENTINEL;
        bad += traps_taken() != before + 1;
    }
    __asm__ volatile("mtmsr %0\n isync" : : "r"(msr));

    set_fpscr(0);
    x_fadd_rc(huge, 0, huge, &cr);
    bad += cr != 0x9;                       /* FX and OX */
    set_fpscr(0);
    x_fadd_rc(one, 0, tiny, &cr);
    bad += cr != 0x8;                       /* FX */
    bad += !(mffs() & 0x00020000);          /* FI */
    x_fadd_rc(one, 0, one, &cr);
    bad += (mffs() & 0x00020000) != 0;
    set_fpscr(0);
    STATUS[6] = bad;
}

static u32 ticks(void)
{
    u32 t;

    __asm__ volatile("mftb %0" : "=r"(t));
    return t;
}

#define ROUNDS 4000000

static void bench(void)
{
    static const u64 v[3] = { 0x3fb999999999999aULL, 0x3fefffe000000000ULL,
                              0x3fd5555555555555ULL };
    static const u64 zero = 0;
    u32 t;

    /* inexact results, as graphics code gives: four multiply-adds a round */
    t = ticks();
    __asm__ volatile("mtctr %0\n lfd 0,%2\n mtfsf 255,0\n"
                     "lfd 1,0(%1)\n lfd 2,8(%1)\n lfd 3,16(%1)\n"
                     "1: fmadd 4,1,2,3\n fmadd 5,4,2,1\n"
                     "fmadds 6,2,2,2\n fadd 7,4,5\n bdnz 1b"
                     :: "r"(ROUNDS), "b"(v), "m"(zero)
                     : "ctr", "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6",
                       "fr7", "memory");
    BENCH[0] = ticks() - t;
    BEAT++;

    t = ticks();
    __asm__ volatile("mtctr %0\n"
                     "1: lfs 1,0(%1)\n lfs 2,4(%1)\n stfs 1,8(%1)\n"
                     "stfs 2,12(%1)\n bdnz 1b"
                     :: "r"(ROUNDS), "b"(src)
                     : "ctr", "fr1", "fr2", "memory");
    BENCH[1] = ticks() - t;
    BEAT++;

    t = ticks();
    for (u32 i = 0; i < ROUNDS / 4; i++) {
        lmw_tab[(14 - 5) * 2](src, dst);
        lmw_tab[(14 - 5) * 2 + 1](src, dst);
    }
    BENCH[2] = ticks() - t;
}

int main(void)
{
    arithmetic();
    sequences();
    conversions();
    multiple();
    exceptions();
    bench();
    /*
     * Leave an inexact result that nothing has looked at, for run.py to read
     * FPSCR[FI] through the monitor.
     */
    set_fpscr(STICKY);
    {
        static const u64 v[2] = { 0x3ff0000000000000ULL,
                                  0x4008000000000000ULL };

        __asm__ volatile("lfd 1,0(%0)\n lfd 2,8(%0)\n fdiv 3,1,2"
                         :: "b"(v) : "fr1", "fr2", "fr3");
    }
    __asm__ volatile("sync" ::: "memory");
    STATUS[0] = MAGIC;
    return 0;
}
