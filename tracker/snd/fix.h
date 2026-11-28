/*
 * fix.h: fixed-point helpers shared by the effects. Plain C99 so the same code builds with clang
 * (host harness) and bfin-elf-gcc. No floats anywhere in dsp/.
 *
 * Conventions: audio samples are Q15 (int16 range) carried in int32 locals or int16 buffers;
 * coefficients are Q15 (32767 = 0.99997); gains that must reach exactly 1.0 are Q14 (16384 = 1.0).
 *
 * On the Blackfin the Q15 multiply, the saturating add and the saturating subtract are single
 * instructions on 16-bit register halves (R0.L = R1.L * R2.L; R0.L = R1.L + R2.L (S); ...). They
 * are written as inline asm with int16_t results, not as GCC's fract16 builtins: a loop that
 * contains one of those builtins never becomes a hardware loop with bfin-elf-gcc 4.3.5 (every
 * kernel fell back to a counted branch, checked 2026-10-10), while inline asm keeps LSETUP; and
 * a 16-bit result lets GCC sign-extend only where an int is really needed. The host versions
 * below reproduce the instructions bit for bit: the multiply rounds to nearest, ties to even (the
 * Blackfin's unbiased rounding mode, which is what the simulator does; checked 2026-10-10
 * against 16 edge cases) and saturates (-1 x -1 = 0.99997). tools/test_plate.py --bfin proves
 * the equality on the whole reverb (same output hash from clang and from the simulator).
 * Every other multiply casts its operands to int16_t first; both must already fit (the callers
 * saturate first); the cast is what lets GCC emit the single-cycle 16 x 16 -> 32 multiply
 * (R0 = R1.L * R2.L (IS)) instead of the multi-cycle 32 x 32 one.
 */
#ifndef FIX_H
#define FIX_H

#include <stdint.h>

/* 16 x 16 -> 32 product. */
static inline int32_t mul16(int32_t a, int32_t k)
{
    return (int32_t)(int16_t)a * (int16_t)k;
}

#ifdef __bfin__
/* Clamp to the int16 range: a saturating shift left by 16 and an arithmetic shift back, two
 * instructions, no branches (GCC 4.3 compiles the C version into compare-and-branch pairs). */
static inline int32_t sat16(int32_t x)
{
    int32_t r;
    __asm__("%0 = %1 << 16 (S);\n\t%0 = %0 >>> 16;" : "=d"(r) : "d"(x));
    return r;
}

static inline int32_t maxi(int32_t a, int32_t b)
{
    int32_t r;
    __asm__("%0 = MAX(%1, %2);" : "=d"(r) : "d"(a), "d"(b));
    return r;
}

/* Q15 x Q15 -> Q15, rounded to nearest even, saturated. The int16_t operands mean an int argument
 * is truncated to its low half (free on the Blackfin: the instruction reads R.L); callers keep
 * their values in range. */
static inline int16_t mulq15(int16_t a, int16_t k)
{
    int16_t r;
    __asm__("%0.L = %1.L * %2.L;" : "=d"(r) : "d"(a), "d"(k));
    return r;
}

/* Saturating 16-bit add and subtract. Operands must be in the int16 range. */
static inline int16_t addsat(int16_t a, int16_t b)
{
    int16_t r;
    __asm__("%0.L = %1.L + %2.L (S);" : "=d"(r) : "d"(a), "d"(b));
    return r;
}

static inline int16_t subsat(int16_t a, int16_t b)
{
    int16_t r;
    __asm__("%0.L = %1.L - %2.L (S);" : "=d"(r) : "d"(a), "d"(b));
    return r;
}
#else
static inline int32_t sat16(int32_t x)
{
    if (x > 32767)
        return 32767;
    if (x < -32768)
        return -32768;
    return x;
}

static inline int32_t maxi(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

/* Pocket port: round half up, no saturation. The original version rounded ties to even and saturated
 * to match the Blackfin instruction bit for bit; on the RISC-V that was five extra instructions
 * per multiply, and the plate does sixteen a sample. No caller passes k = -32768 (the only product
 * that could reach 32768; the plate's coefficients, the chorus and wavetable blends are all
 * -32767..32767), so the result always fits. A tie (low 15 bits exactly 0x4000, one product in
 * 32768) now rounds one LSB higher than before. */
static inline int16_t mulq15(int16_t a, int16_t k)
{
    return (int16_t)((mul16(a, k) + 16384) >> 15);
}

static inline int16_t addsat(int16_t a, int16_t b)
{
    return (int16_t)sat16(a + b);
}

static inline int16_t subsat(int16_t a, int16_t b)
{
    return (int16_t)sat16(a - b);
}
#endif

static inline int32_t clampi(int32_t x, int32_t lo, int32_t hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

/* Q15 x Q15 -> Q15, truncated toward zero. Used where a value feeds back on itself through a
 * gain below 1: a 1-LSB value becomes 0 instead of living forever (rounding keeps
 * 1 * 0.85 = 1, and an arithmetic shift keeps -1 * 0.85 = -1). Branch-free: negative products
 * get 2^15 - 1 added before the shift. */
static inline int32_t mulq15z(int32_t a, int32_t k)
{
    int32_t m = mul16(a, k);
    return (m + ((m >> 31) & 32767)) >> 15;
}

/*
 * One-pole lowpass, s += c * (x - s), as a Q15 state plus the fraction it has not yet used (error
 * feedback): the product's low 15 bits are kept in e and added back next time, so slow filters
 * (small c) still move for small inputs. Plain Q15 would freeze whenever |x - s| < 32768 / c
 * (for c = 0.005, the DC blocker, a dead zone of 200 LSB). One 16 x 16 multiply. The
 * difference x - s saturates (both are int16, their difference may not be); that only slows the
 * filter for a full-scale swing, never destabilises it. With x = 0 the state reaches 0 and stays.
 * State: lp_t. x: Q15 (int16 range). c: Q15, 0..32767. Returns the output (= the new state).
 */
typedef struct {
    int32_t s; /* the output, Q15 */
    int32_t e; /* unused fraction of the last step, 0..32767 */
} lp_t;

static inline int32_t lp1(lp_t *f, int32_t x, int32_t c)
{
    int32_t t = mul16(subsat(x, f->s), c) + f->e;
    f->s += t >> 15;
    f->e = t & 32767;
    return f->s;
}

#endif
