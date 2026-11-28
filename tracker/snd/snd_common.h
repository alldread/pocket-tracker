/*
 * snd_common.h: constants and small helpers shared by the float engines (drums, bass, keys, fx).
 *
 * Ported from keeb-groovebox src/common.h (SOURCE.txt). The Pocket renders at 48 kHz, so SR moved
 * from 44100 to 48000; the fixed point blocks (plate, chorus, wavetable) had their tables
 * regenerated for 48 kHz instead (tools/gen_*.py).
 *
 * Rules for everything in snd/: plain C99, float only (no double, every literal has an f, every
 * libm call is the f variant), no malloc and no OS calls in the render path.
 */
#ifndef PT_SND_COMMON_H
#define PT_SND_COMMON_H

#include <stdint.h>
#include <math.h>
#include <string.h>

#define SR 48000
#define BLOCK 64                 /* frames per internal block: the fixed point blocks want at most 64 */
#define SR_F 48000.f

#define PI_F 3.14159265358979f
#define TWO_PI 6.283185307179586f

static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline int iclamp(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float db2lin(float db) { return powf(10.f, db / 20.f); }
static inline float midi2hz(float m) { return 440.f * powf(2.f, (m - 69.f) / 12.f); }

/* A cheap tanh with the right shape for soft clipping (one divide). */
/* division free soft clip for per sample filter stages: a cubic that reaches +-1 at |x| = 1.5
 * (fmin/fmax are single instructions on the Pocket's FPU; fast_tanh costs a divide per call) */
static inline float fast_sat(float x)
{
    float t = fminf(1.5f, fmaxf(-1.5f, x));
    return t * (1.f - t * t * (4.f / 27.f));
}

/* fast_tanh without the divide: an odd polynomial fitted to fast_tanh on [-2.2, 2.2] (max error
 * 0.007), clamped past it. The drums use it per sample per pad (2026-10-21: the divide was about
 * 5% of the Pocket's CPU in the snare roll; the stems moved under 0.3 dB). */
static inline float fast_tanh_poly(float x)
{
    float t = fminf(2.2f, fmaxf(-2.2f, x)), t2 = t * t;
    return t * (0.98658735f + t2 * (-0.24762072f + t2 * (0.04494951f + t2 * -0.00346503f)));
}

static inline float fast_tanh(float x)
{
    if (x > 3.f) return 1.f;
    if (x < -3.f) return -1.f;
    float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}

/* sin(2 pi ph) for ph in 0..1: a parabola with the classic 0.225 correction, largest error about
 * 0.1 % of full scale, four multiplies. The drums use it per sample where the groovebox called
 * sinf (musl's sinf is a few hundred cycles on the RISC-V). */
static inline float fsin01(float ph)
{
    float x = ph < 0.5f ? ph : ph - 1.f;          /* -0.5 .. 0.5 cycles */
    float y = 16.f * x * (0.5f - fabsf(x));       /* 1 at x = 0.25, -1 at x = -0.25 */
    return y * (0.225f * (fabsf(y) - 1.f) + 1.f);
}

/* phase accumulator wrap for a phase in 0..2 (ph - 1 is exact there). The Pocket's GCC makes a
 * compare and branch of every form of this (a subtracted compare, a truncation, a select on the
 * float's bits were all tried on 2026-10-21), so it is written the plain way. */
static inline float wrap01(float ph) { return ph >= 1.f ? ph - 1.f : ph; }

/* +1 for a phase under a half, -1 past it (a square wave) */
static inline float sq01(float ph) { return ph < 0.5f ? 1.f : -1.f; }

/* 2^x in float only. musl's exp2f / expf / powf run on software double on the Pocket (no D
 * extension: six __muldf3 and six __adddf3 per call, about a thousand cycles), so anything that
 * runs once per block uses this instead: the integer part goes into the exponent bits and a degree
 * six Chebyshev fit covers 2^f for f in -0.5..0.5. Largest relative error 1.1e-7 (two float ulps),
 * checked over -20..20 against the exact value. About twenty instructions. x must be finite. */
static inline float fast_exp2f(float x)
{
    if (x > 126.f) x = 126.f;
    if (x < -125.f) x = -125.f;
    int i = (int)(x + 0.5f) - (x + 0.5f < 0.f ? 1 : 0);   /* floor(x + 0.5) */
    float f = x - (float)i;
    float p = 0.000154614449f;
    p = p * f + 0.0013400428f;
    p = p * f + 0.00961805694f;
    p = p * f + 0.0555032715f;
    p = p * f + 0.240226507f;
    p = p * f + 0.693147182f;
    p = p * f + 1.f;
    union { uint32_t u; float f; } e;
    e.u = (uint32_t)(i + 127) << 23;
    return p * e.f;
}
static inline float fast_expf(float x) { return fast_exp2f(x * 1.44269504f); }

/* log2(x) for x > 0 in float only, the twin of fast_exp2f for the per block level detectors: the
 * exponent bits give the integer part, the mantissa is folded onto 1/sqrt2 .. sqrt2 and a degree
 * five least squares fit covers log2 of that (largest error 1.5e-5, 0.0001 dB). Zero, negatives,
 * NaN and denormals all return -126 (the floor the callers clamp to). About twenty instructions. */
static inline float fast_log2f(float x)
{
    union { float f; uint32_t u; } v;
    v.f = x;
    if (!(x > 0.f) || v.u < 0x00800000u) return -126.f;
    int e = (int)((v.u >> 23) & 255u) - 127;
    v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;       /* the mantissa as 1 .. 2 */
    float m = v.f;
    if (m > 1.41421356f) { m *= 0.5f; e++; }       /* fold onto 0.707 .. 1.414 */
    float f = m - 1.f;
    float p = 0.24849784f;
    p = p * f - 0.39541313f;
    p = p * f + 0.48763892f;
    p = p * f - 0.72006375f;
    p = p * f + 1.4425322f;
    p = p * f;
    return (float)e + p;
}

/* tan(x) for 0 <= x < 1.5 (the SVF warp, pi * hz / sr with hz below 0.47 sr) in float only: a sine
 * series to x^11 over a cosine series to x^12. Measured against tanf: within float rounding below
 * 1.3 rad, 2e-4 relative at the 1.5 clamp (the series are truncated; the only caller clamps at
 * 0.47 sr = 1.4765 rad, where that error sits above 20 kHz). The demo renders bit identically to
 * the tanf version. Same reason as fast_exp2f: musl's tanf runs on software double here. */
static inline float fast_tanf(float x)
{
    if (x < 0.f) x = 0.f;
    if (x > 1.5f) x = 1.5f;
    float x2 = x * x;
    float sn = 1.f / 39916800.f;
    sn = sn * x2 - 1.f / 362880.f; sn = -sn;      /* +x^9/9! - x^11/11! */
    sn = sn * x2 + 1.f / 5040.f;  sn = -sn;        /* ... the signs alternate */
    sn = sn * x2 + 1.f / 120.f;   sn = -sn;
    sn = sn * x2 + 1.f / 6.f;     sn = -sn;
    sn = sn * x2 + 1.f;
    sn *= x;
    float cs = -1.f / 479001600.f;
    cs = cs * x2 + 1.f / 3628800.f;
    cs = cs * x2 - 1.f / 40320.f;
    cs = cs * x2 + 1.f / 720.f;
    cs = cs * x2 - 1.f / 24.f;
    cs = cs * x2 + 1.f / 2.f;
    cs = -cs * x2 + 1.f;
    return sn / cs;
}

/* sin(2 pi p) for a phase p in 0..1, for LFOs: each half cycle is cos(pi t / 2) on t in -1..1 as an
 * even series to t^8 (under 4e-5 off, far below what a vibrato or a wobble can show). */
static inline float fast_sin2pi(float p)
{
    p -= (float)(int)p; if (p < 0.f) p += 1.f;
    float t = p < 0.5f ? (p * 4.f - 1.f) : (p * 4.f - 3.f);
    float t2 = t * t;
    float c = 0.000919260f;
    c = -c * t2 + 0.0208634807f;
    c = -c * t2 + 0.253669508f;
    c = -c * t2 + 1.23370055f;
    c = -c * t2 + 1.f;
    return p < 0.5f ? c : -c;
}

/* One-pole smoothing coefficient for a time constant in ms: y += c * (x - y). */
static inline float onepole_coef(float ms)
{
    if (ms < 0.01f) return 1.f;
    return 1.f - expf(-1.f / (ms * 0.001f * SR_F));
}

/* Exponential decay multiplier that reaches -60 dB after t seconds. */
static inline float decay_coef(float seconds)
{
    if (seconds < 0.0005f) seconds = 0.0005f;
    return expf(-6.907755f / (seconds * SR_F));
}

/* Tiny LCG noise, -1..1. */
static inline float frand(uint32_t *s)
{
    /* the top 24 bits as a signed integer (flipping the sign bit before the arithmetic shift is
     * the old `>> 8 & 0xFFFFFF` minus 2^23), scaled by a power of two: every step is exact, so
     * this is bit for bit the old `/ 8388608.f - 1.f` with one float op fewer (2026-10-21) */
    *s = *s * 1664525u + 1013904223u;
    return (float)((int32_t)(*s ^ 0x80000000u) >> 8) * (1.f / 8388608.f);
}

/* Cytomic / Simper state-variable filter: stable at any cutoff, used for tone controls. */
typedef struct { float ic1, ic2, g, k, a1, a2, a3; } svf_t;
static inline void svf_set(svf_t *f, float hz, float res)
{
    hz = clampf(hz, 20.f, 20000.f);
    f->g = tanf(PI_F * hz / SR_F);
    f->k = 2.f - 1.9f * clampf(res, 0.f, 1.f);
    f->a1 = 1.f / (1.f + f->g * (f->g + f->k));
    f->a2 = f->g * f->a1;
    f->a3 = f->g * f->a2;
}
static inline void svf_init(svf_t *f, float hz, float res) { f->ic1 = f->ic2 = 0.f; svf_set(f, hz, res); }
/* Returns the lowpass; *hp and *bp get the other outputs when wanted. */
static inline float svf_tick(svf_t *f, float v0, float *hp, float *bp)
{
    float v3 = v0 - f->ic2;
    float v1 = f->a1 * f->ic1 + f->a2 * v3;
    float v2 = f->ic2 + f->a2 * f->ic1 + f->a3 * v3;
    f->ic1 = 2.f * v1 - f->ic1;
    f->ic2 = 2.f * v2 - f->ic2;
    if (bp) *bp = v1;
    if (hp) *hp = v0 - f->k * v1 - v2;
    return v2;
}

/* One-pole lowpass and highpass. */
typedef struct { float y; float c; } lp1f_t;
static inline void lp1f_set(lp1f_t *l, float hz) { l->c = 1.f - expf(-TWO_PI * clampf(hz, 5.f, 20000.f) / SR_F); }
static inline float lp1f_tick(lp1f_t *l, float x) { l->y += l->c * (x - l->y); return l->y; }
typedef struct { float y, xl; float c; } hp1_t;
static inline void hp1_set(hp1_t *h, float hz) { h->c = expf(-TWO_PI * clampf(hz, 5.f, 20000.f) / SR_F); }
static inline float hp1_tick(hp1_t *h, float x) { h->y = h->c * (h->y + x - h->xl); h->xl = x; return h->y; }

/* float -1..1 to int16 with saturation (a NaN becomes 0 instead of undefined behaviour) */
static inline int16_t f2s16(float x)
{
    float y = x * 32767.f;
    if (y > 32767.f) return 32767;
    if (y < -32768.f) return -32768;
    if (!(y == y)) return 0;
    return (int16_t)y;
}

#endif
