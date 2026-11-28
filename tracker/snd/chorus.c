/* chorus: Juno-style chorus, fixed point. The design is described in chorus.h. */
#include "chorus.h"

#include <string.h>

#include "fix.h"
#include "chorus_tables.h"

/*
 * Every stage is its own small function with a hardware loop and a handful of live values
 * (bfin-elf-gcc 4.3.5 inlines them otherwise and runs out of registers inside the loops: the
 * plate's lesson, docs/cpu-budget.md).
 */
#if defined(__GNUC__)
#define CH_KERNEL static __attribute__((noinline))
#else
#define CH_KERNEL static
#endif

void chorus_init(chorus_t *c, int16_t *ring)
{
    memset(c, 0, sizeof *c);
    c->ring = ring;
    c->snap = 1;
    /* Sensible values in case chorus_process ever runs before chorus_set_knobs. */
    c->tone = ch_tone_table[CH_TONE_N - 1];
    c->dry = 8192;
    c->wet = 8192;
    c->cur[0] = c->cur[1] = CH_CENTRE_I << 8;
}

/* a + (b - a) * f / 32768, f = 0..32767, without overflowing 32 bits (|b - a| can be 55 million
 * for the LFO increments). Exact integer arithmetic on both compilers. */
static int32_t lerp_q15(int32_t a, int32_t b, int32_t f)
{
    int32_t d = b - a, m;
    int neg = d < 0;
    if (neg)
        d = -d;
    m = (d >> 15) * f + (((d & 32767) * f) >> 15);
    return neg ? a - m : a + m;
}

/* Triangle wave, -32768 .. 32767, from a 32-bit phase: rises over the first half, falls over the second. */
static int32_t tri_q15(uint32_t ph)
{
    int32_t h = (int32_t)(ph >> 16); /* 0 .. 65535 */
    return h < 32768 ? h * 2 - 32768 : 32767 - (h - 32768) * 2;
}

/* The blue knob: a mode, or a point on the glide between two (chorus_tables.h has the zones). */
static void mode_from_blue(int32_t kb, uint32_t *inc, int32_t *centre, int32_t *exc, int16_t *ind)
{
    int32_t f;
    if (kb <= CH_BLUE_I_END) {
        *inc = CH_INC_I;
        *centre = CH_CENTRE_I;
        *exc = CH_EXC_I;
        *ind = 0;
    } else if (kb < CH_BLUE_II_LO) {
        f = ((kb - CH_BLUE_I_END) << 15) / CH_BLUE_GLIDE;
        *inc = (uint32_t)lerp_q15((int32_t)CH_INC_I, (int32_t)CH_INC_II, f);
        *centre = lerp_q15(CH_CENTRE_I, CH_CENTRE_II, f);
        *exc = lerp_q15(CH_EXC_I, CH_EXC_II, f);
        *ind = f < 16384 ? 0 : 16384;
    } else if (kb <= CH_BLUE_II_HI) {
        *inc = CH_INC_II;
        *centre = CH_CENTRE_II;
        *exc = CH_EXC_II;
        *ind = 16384;
    } else if (kb < CH_BLUE_III_LO) {
        f = ((kb - CH_BLUE_II_HI) << 15) / CH_BLUE_GLIDE;
        *inc = (uint32_t)lerp_q15((int32_t)CH_INC_II, (int32_t)CH_INC_III, f);
        *centre = lerp_q15(CH_CENTRE_II, CH_CENTRE_III, f);
        *exc = lerp_q15(CH_EXC_II, CH_EXC_III, f);
        *ind = f < 16384 ? 16384 : 32767;
    } else {
        *inc = CH_INC_III;
        *centre = CH_CENTRE_III;
        *exc = CH_EXC_III;
        *ind = 32767;
    }
}

void chorus_set_knobs(chorus_t *c, int32_t blue, int32_t green, int32_t white, int32_t orange)
{
    int32_t kb = clampi(blue, 0, 32767);
    int32_t kg = clampi(green, 0, 32767);
    int32_t kw = clampi(white >> 10, 0, CH_TONE_N - 1);
    int32_t ko = clampi(orange, 0, 32767);
    int32_t centre, exc, tri, m, m14, i;
    uint32_t inc;

    mode_from_blue(kb, &inc, &centre, &exc, &c->mode_ind);
    /* green: 0 = no sweep, 16384 = the Juno's, 32767 = twice it (exc <= 20,829 x 32,767 fits) */
    exc = (exc * kg) >> 14;
    if (exc > centre - CHORUS_MIN_DELAY_Q8)
        exc = centre - CHORUS_MIN_DELAY_Q8;
    if (exc > CHORUS_MAX_DELAY_Q8 - centre)
        exc = CHORUS_MAX_DELAY_Q8 - centre;
    c->inc = inc;
    c->centre_q8 = centre;
    c->exc_q8 = exc;

    /* the LFO, advanced to the end of this block; the delays slew toward it over the block */
    c->lfo += inc;
    tri = tri_q15(c->lfo);
    m = (exc * tri) >> 7; /* Q8 samples x Q15 -> Q23, to Q16 samples (|exc x tri| < 2^31) */
    for (i = 0; i < 2; i++) {
        int32_t target = (centre << 8) + (i ? -m : m);
        if (c->snap) {
            c->cur[i] = target;
            c->slew[i] = 0;
        } else {
            /* at most CHORUS_SLEW_MAX per sample; truncating toward zero never overshoots */
            int32_t d = clampi(target - c->cur[i], -CHORUS_SLEW_MAX * CHORUS_BLOCK, CHORUS_SLEW_MAX * CHORUS_BLOCK);
            c->slew[i] = d >= 0 ? d >> 6 : -((-d) >> 6);
        }
    }
    c->snap = 0;
    c->lfo_pos[0] = (int16_t)((tri + 32768) >> 1);
    c->lfo_pos[1] = (int16_t)(32767 - c->lfo_pos[0]);

    c->tone = ch_tone_table[kw];
    m14 = (ko + 1) >> 1; /* 0 .. 16384 */
    c->dry = 16384 - m14;
    c->wet = m14;
}

/* ring[t + i] = x[i], the block split where the ring wraps so the loop runs on a plain pointer. */
CH_KERNEL void wr_block(int16_t *b, uint32_t t, const int16_t *x, int n)
{
    uint32_t wi = t & CHORUS_RING_MASK;
    while (n > 0) {
        int m = n, i;
        int16_t *wp = b + wi;
        if ((int)(CHORUS_RING - wi) < m)
            m = (int)(CHORUS_RING - wi);
        for (i = 0; i < m; i++)
            wp[i] = x[i];
        x += m;
        n -= m;
        wi = (wi + (uint32_t)m) & CHORUS_RING_MASK;
    }
}

/* out[i] = the ring read at t + i minus a delay that starts at len (Q16 samples) and changes by
 * slew per sample, linearly interpolated between the two nearest samples: p[0] (1 - g) + p[1] g
 * with g the top 15 fraction bits, two of the chip's fractional multiplies (dsp/common/fix.h; the
 * weights sum to 32767/32768, 0.0003 dB short of unity). The read position is one Q16 counter
 * advancing by 1 - slew per sample; the ring size divides 65536, so it can wrap freely, and the
 * mirror entry at ring[CHORUS_RING] keeps p[1] in bounds without a second mask. Returns the delay
 * after the block. 14 instructions per sample on the Blackfin (was 26 with masked 32-bit math). */
CH_KERNEL int32_t tap_block(const int16_t *b, uint32_t t, int32_t len, int32_t slew, int16_t *out, int n)
{
    uint32_t rpos = (t << 16) - (uint32_t)len;
    const uint32_t inc = 0x10000u - (uint32_t)slew;
    int i;
    for (i = 0; i < n; i++) {
        const int16_t *p = b + ((rpos >> 16) & CHORUS_RING_MASK);
        int16_t g = (int16_t)((rpos >> 1) & 0x7FFF);
        out[i] = (int16_t)(mulq15(p[0], (int16_t)(32767 - g)) + mulq15(p[1], g));
        rpos += inc;
    }
    return len + slew * n;
}

/* w[i] = two one-pole lowpasses over (a[i] + b[i]) / 2: the two lines summed, then the BBD path's
 * band limit. Plain Q15 one-poles (s += c (x - s)) on int16 states; c is at least 0.59, so no
 * error feedback is needed. */
CH_KERNEL void wet_block(const int16_t *a, const int16_t *b, int32_t *s1p, int32_t *s2p, int16_t c, int16_t *w, int n)
{
    int16_t s1 = (int16_t)*s1p, s2 = (int16_t)*s2p;
    int i;
    for (i = 0; i < n; i++) {
        int16_t x = (int16_t)((a[i] + b[i]) >> 1);
        s1 = addsat(s1, mulq15(subsat(x, s1), c));
        s2 = addsat(s2, mulq15(subsat(s1, s2), c));
        w[i] = s2;
    }
    *s1p = s1;
    *s2p = s2;
}

/* buf[i] = dry x buf[i] + wet x w[i]. The Q14 gains sum to exactly 1.0, so the result always fits
 * int16 without saturating (|sum| <= 32768 x 16384). Returns the wet peak. */
CH_KERNEL int32_t mix_block(int16_t *buf, const int16_t *w, int32_t dry, int32_t wet, int n)
{
    int32_t peak = 0;
    int i;
    for (i = 0; i < n; i++) {
        int32_t ww = w[i];
        peak = maxi(peak, ww ^ (ww >> 31)); /* |ww| (or |ww| - 1) */
        buf[i] = (int16_t)((mul16(buf[i], dry) + mul16(ww, wet)) >> 14);
    }
    return peak;
}

void chorus_process(chorus_t *c, int16_t *buf, int n)
{
    int16_t a[CHORUS_BLOCK], b[CHORUS_BLOCK], w[CHORUS_BLOCK];
    const uint32_t t = c->t;

    if (n > CHORUS_BLOCK)
        n = CHORUS_BLOCK;
    /* the whole block goes into the ring first; every delay is at least 4 samples, so no read
     * reaches past what was written. Then the mirror entry follows entry 0. */
    wr_block(c->ring, t, buf, n);
    c->ring[CHORUS_RING] = c->ring[0];
    c->cur[0] = tap_block(c->ring, t, c->cur[0], c->slew[0], a, n);
    c->cur[1] = tap_block(c->ring, t, c->cur[1], c->slew[1], b, n);
    wet_block(a, b, &c->lp1, &c->lp2, (int16_t)c->tone, w, n);
    c->peak = mix_block(buf, w, c->dry, c->wet, n);
    c->t = t + (uint32_t)n;
}

/* Groovebox addition (see chorus.h): tone-filter one line per channel, no dry. */
CH_KERNEL void tone_block(const int16_t *a, int32_t *s1p, int32_t *s2p, int16_t c, int16_t *w, int n)
{
    int16_t s1 = (int16_t)*s1p, s2 = (int16_t)*s2p;
    int i;
    for (i = 0; i < n; i++) {
        s1 = addsat(s1, mulq15(subsat(a[i], s1), c));
        s2 = addsat(s2, mulq15(subsat(s1, s2), c));
        w[i] = s2;
    }
    *s1p = s1;
    *s2p = s2;
}

void chorus_process_stereo(chorus_t *c, const int16_t *in, int16_t *outa, int16_t *outb, int n)
{
    int16_t a[CHORUS_BLOCK], b[CHORUS_BLOCK];
    const uint32_t t = c->t;
    if (n > CHORUS_BLOCK)
        n = CHORUS_BLOCK;
    wr_block(c->ring, t, in, n);
    c->ring[CHORUS_RING] = c->ring[0];
    c->cur[0] = tap_block(c->ring, t, c->cur[0], c->slew[0], a, n);
    c->cur[1] = tap_block(c->ring, t, c->cur[1], c->slew[1], b, n);
    tone_block(a, &c->lp1, &c->lp2, (int16_t)c->tone, outa, n);
    tone_block(b, &c->lp3, &c->lp4, (int16_t)c->tone, outb, n);
    c->t = t + (uint32_t)n;
}
