/* plate: Dattorro plate reverb, fixed point. The design is described in plate.h. */
#include "plate.h"

#include <string.h>

#include "fix.h"
#include "plate_tables.h"

/* Allpass coefficients (Dattorro Table 1): input diffusion 1 = 0.75, 2 = 0.625; decay
 * diffusion 1 = 0.70 with his negative sign, decay diffusion 2 = 0.50. */
#define K_IN12 24576
#define K_IN34 20480
#define K_DIFF1 (-22938)
#define K_DIFF2 16384
/* Output level: Dattorro's 0.6 on the tap sum. The sum is divided by 8 first (so it fits a
 * 16-bit multiply) and scaled by 4.8 in Q12. */
#define G_OUT_Q12 19661
/* Blue knob: size 0.2 .. 1.0 of the tabled lengths, decay 0.30 .. 0.85. */
#define SIZE_MIN 6554
#define SIZE_SPAN 26214
#define DECAY_MIN 9830
#define DECAY_SPAN 18022
/* White knob: predelay samples per step (3.75 ms at the plate's 24 kHz), 32 steps = 120 ms. */
#define PRE_STEP 90
/* The modulated allpasses slew by at most 1/16 sample per sample (Q16): a pitch bend of 6%
 * while they move. */
#define SLEW_MAX 4096

/*
 * Every stage is its own small function with a hardware loop and a handful of live values. Left
 * to itself GCC 4.3 inlines them all into plate_process, runs out of registers and reloads
 * pointers from the stack inside the loops: the first build's modulated allpass took 36
 * instructions per sample and the predelay read 29; as standalone kernels they take about half.
 */
#if defined(__GNUC__)
#define PL_KERNEL static __attribute__((noinline))
#else
#define PL_KERNEL static
#endif

/* Dattorro's lengths, in VL_* order (the predelay is set from the white knob, not scaled). */
static const int16_t vl_base[VL_COUNT] = {
    0, PL_N_AP1L, PL_N_D1L, PL_N_AP2L, PL_N_D2L, PL_N_AP1R, PL_N_D1R, PL_N_AP2R, PL_N_D2R
};

void plate_init(plate_t *p, int16_t *lines)
{
    memset(p, 0, sizeof *p);
    p->lines = lines;
    p->snap = 1;
    /* Sensible values in case plate_process ever runs before plate_set_knobs. */
    p->size = SIZE_MIN + SIZE_SPAN / 2;
    p->decay = DECAY_MIN + DECAY_SPAN / 2;
    p->damp = pl_damp_table[64];
    p->dry = 16384;
}

/* End the current crossfade: every line and tap reads its new delay only from now on. */
static void fade_done(plate_t *p)
{
    int i;
    for (i = 0; i < VL_COUNT; i++)
        p->xf_line[i] = 0;
    for (i = 0; i < PLATE_TAPS; i++)
        p->xf_tap[i] = 0;
    p->fade_blocks = 0;
    p->fade_f = 0;
}

void plate_set_knobs(plate_t *p, int32_t blue, int32_t green, int32_t white, int32_t orange)
{
    int32_t kb = clampi(blue >> 7, 0, 128);
    int32_t kg = clampi(green >> 7, 0, 128);
    int32_t kw = clampi(white >> 9, 0, 32);
    int32_t ko = clampi(orange, 0, 32767);
    int32_t want[VL_COUNT], tapw[PLATE_TAPS];
    int32_t exc_l, exc_r, i, nl, nt;

    p->size = SIZE_MIN + ((SIZE_SPAN * kb) >> 7); /* 6554 .. 32768 */
    if (p->size > 32767)
        p->size = 32767; /* so the length products below are 16 x 16 multiplies */
    p->decay = DECAY_MIN + ((DECAY_SPAN * kb) >> 7);
    p->damp = pl_damp_table[kg];
    p->dry = clampi(32767 - ko, 0, 16384); /* Q14: both at full in the middle of the knob */
    p->wet = clampi(ko, 0, 16384);

    /* the two modulated allpasses: size plus the LFO, slewed toward the target over the block */
    p->lfo_l += PL_LFO_INC_L;
    p->lfo_r += PL_LFO_INC_R;
    exc_l = (pl_sine[p->lfo_l >> 24] * PL_EXCURSION) << 1; /* Q15 x samples -> Q16 samples */
    exc_r = (pl_sine[p->lfo_r >> 24] * PL_EXCURSION) << 1;
    for (i = 0; i < 2; i++) {
        int32_t li = i ? VL_AP1R : VL_AP1L;
        int32_t target = ((mul16(vl_base[li], p->size) >> 15) << 16) + (i ? exc_r : exc_l);
        if (p->snap) {
            p->len[li] = target;
            p->slew[li] = 0;
        } else {
            /* at most SLEW_MAX per sample; truncating toward zero leaves a residue below 1/1000
             * sample rather than hunting around the target */
            int32_t d = clampi(target - p->len[li], -SLEW_MAX * PLATE_BLOCK, SLEW_MAX * PLATE_BLOCK);
            p->slew[li] = d >= 0 ? d >> 6 : -((-d) >> 6);
        }
    }

    /* whole-sample lines and output taps: where the knobs want them */
    for (i = 0; i < VL_COUNT; i++)
        want[i] = i == VL_PRE ? kw * PRE_STEP : mul16(vl_base[i], p->size) >> 15;
    for (i = 0; i < PLATE_TAPS; i++)
        tapw[i] = mul16(pl_tap_base[i], p->size) >> 15;

    if (p->snap) {
        for (i = 0; i < VL_COUNT; i++)
            p->dly[i] = p->dly_old[i] = want[i];
        for (i = 0; i < PLATE_TAPS; i++)
            p->tap[i] = p->tap_old[i] = tapw[i];
        fade_done(p);
        p->snap = 0;
        return;
    }

    /* advance the running crossfade; when it ends, pick what the next one moves */
    if (p->fade_blocks) {
        p->fade_f += PLATE_FADE_STEP * PLATE_BLOCK;
        if (--p->fade_blocks == 0)
            fade_done(p);
    }
    if (p->fade_blocks)
        return;
    nl = 0;
    for (i = 0; i < VL_COUNT && nl < PLATE_FADE_LINES; i++) {
        int32_t j = p->next_line;
        p->next_line = (uint8_t)(j + 1 == VL_COUNT ? 0 : j + 1);
        if (VL_IS_FRAC(j) || p->dly[j] == want[j])
            continue;
        p->dly_old[j] = p->dly[j];
        p->dly[j] = want[j];
        p->xf_line[j] = 1;
        nl++;
    }
    nt = 0;
    for (i = 0; i < PLATE_TAPS && nt < PLATE_FADE_TAPS; i++) {
        int32_t j = p->next_tap;
        p->next_tap = (uint8_t)(j + 1 == PLATE_TAPS ? 0 : j + 1);
        if (p->tap[j] == tapw[j])
            continue;
        p->tap_old[j] = p->tap[j];
        p->tap[j] = tapw[j];
        p->xf_tap[j] = 1;
        nt++;
    }
    if (nl | nt) {
        p->fade_blocks = PLATE_FADE_BLOCKS;
        p->fade_f = 0;
    }
}

/*
 * The block runs stage by stage: every line in the feedback paths is longer than a block
 * (the shortest, AP1 at the smallest size, is 217 samples at 48 kHz), so a stage can process all
 * PLATE_BLOCK samples before the next stage starts and still read exactly what sample-by-sample
 * processing would have read. The predelay (which may be 0) is written before it is read, and
 * the output taps (some shorter than a block) run after every write.
 *
 * Whole-sample stages run on plain pointers: a block crosses a ring's end at most once, so each
 * kernel cuts the block where a read or write pointer would wrap and runs its loop on each piece.
 * Inside the loops every access is a post-increment load or store; masking each index instead
 * cost about six instructions per access. Only the two modulated allpasses mask their reads
 * (their read position does not move uniformly).
 */

/* a * (1 - f) + b * f, f = facc >> 8 in Q15 (0 .. 32767): the crossfade blend. */
static inline int32_t blend(int32_t a, int32_t b, int32_t facc)
{
    int32_t f = facc >> 8;
    return addsat(mulq15(a, 32767 - f), mulq15(b, f));
}

/* input: DC blocker, bandwidth lowpass, then x 0.5 for headroom in the tank */
PL_KERNEL void in_block(lp_t *dcp, int32_t *bwp, const int16_t *buf, int16_t *in, int n)
{
    lp_t dc = *dcp;
    int32_t bw = *bwp;
    int i;
    for (i = 0; i < n; i++) {
        int32_t x = buf[i];
        int32_t s = subsat(x, lp1(&dc, x, PL_C_DC));
        bw = addsat(bw, mulq15(subsat(s, bw), PL_C_BANDWIDTH));
        in[i] = (int16_t)(bw >> 1);
    }
    *dcp = dc;
    *bwp = bw;
}

/* out[i] = line[t + i - delay] */
PL_KERNEL void rd_block(const int16_t *b, uint32_t mask, uint32_t t, uint32_t delay, int16_t *out, int n)
{
    uint32_t ri = (t - delay) & mask;
    while (n > 0) {
        int m = n, i;
        const int16_t *rp = b + ri;
        if ((int)(mask + 1 - ri) < m)
            m = (int)(mask + 1 - ri);
        for (i = 0; i < m; i++)
            out[i] = rp[i];
        out += m;
        n -= m;
        ri = (ri + (uint32_t)m) & mask;
    }
}

/* out[i] = the line read at d_old blended toward the read at d_new, along the fade ramp */
PL_KERNEL void rd_block_xf(const int16_t *b, uint32_t mask, uint32_t t, uint32_t d_old, uint32_t d_new, int32_t facc, int16_t *out, int n)
{
    uint32_t ro = (t - d_old) & mask, rn = (t - d_new) & mask;
    while (n > 0) {
        int m = n, i;
        const int16_t *po = b + ro, *pn = b + rn;
        if ((int)(mask + 1 - ro) < m)
            m = (int)(mask + 1 - ro);
        if ((int)(mask + 1 - rn) < m)
            m = (int)(mask + 1 - rn);
        for (i = 0; i < m; i++) {
            out[i] = (int16_t)blend(po[i], pn[i], facc);
            facc += PLATE_FADE_STEP;
        }
        out += m;
        n -= m;
        ro = (ro + (uint32_t)m) & mask;
        rn = (rn + (uint32_t)m) & mask;
    }
}

/* line[t + i] = x[i] */
PL_KERNEL void wr_block(int16_t *b, uint32_t mask, uint32_t t, const int16_t *x, int n)
{
    uint32_t wi = t & mask;
    while (n > 0) {
        int m = n, i;
        int16_t *wp = b + wi;
        if ((int)(mask + 1 - wi) < m)
            m = (int)(mask + 1 - wi);
        for (i = 0; i < m; i++)
            wp[i] = x[i];
        x += m;
        n -= m;
        wi = (wi + (uint32_t)m) & mask;
    }
}

/* Schroeder allpass with feedback k, in place: v = x + k z; y = z - k v; store v. */
PL_KERNEL void ap_block(int16_t *b, uint32_t mask, uint32_t t, uint32_t delay, int32_t k, int16_t *x, int n)
{
    uint32_t ri = (t - delay) & mask, wi = t & mask;
    while (n > 0) {
        int m = n, i;
        const int16_t *rp = b + ri;
        int16_t *wp = b + wi;
        if ((int)(mask + 1 - ri) < m)
            m = (int)(mask + 1 - ri);
        if ((int)(mask + 1 - wi) < m)
            m = (int)(mask + 1 - wi);
        for (i = 0; i < m; i++) {
            int32_t z = rp[i];
            int32_t v = addsat(x[i], mulq15(z, k));
            wp[i] = (int16_t)v;
            x[i] = (int16_t)subsat(z, mulq15(v, k));
        }
        x += m;
        n -= m;
        ri = (ri + (uint32_t)m) & mask;
        wi = (wi + (uint32_t)m) & mask;
    }
}

/* The same allpass with its delayed signal z already read (by rd_block_xf, while fading). */
PL_KERNEL void ap_z_block(int16_t *b, uint32_t mask, uint32_t t, int32_t k, const int16_t *z, int16_t *x, int n)
{
    uint32_t wi = t & mask;
    while (n > 0) {
        int m = n, i;
        int16_t *wp = b + wi;
        if ((int)(mask + 1 - wi) < m)
            m = (int)(mask + 1 - wi);
        for (i = 0; i < m; i++) {
            int32_t zz = z[i];
            int32_t v = addsat(x[i], mulq15(zz, k));
            wp[i] = (int16_t)v;
            x[i] = (int16_t)subsat(zz, mulq15(v, k));
        }
        z += m;
        x += m;
        n -= m;
        wi = (wi + (uint32_t)m) & mask;
    }
}

/* The modulated allpass: delay len (Q16 samples) slewing by slew per sample, read with linear
 * interpolation between the two nearest samples (top 8 fraction bits). The read position
 * t - len is one Q16 counter advancing by 1 - slew per sample; its reads are masked (it does
 * not move in whole samples), the write runs on a plain pointer. Ring sizes divide 65536, so
 * the counter can wrap freely. Returns the length after the block. Its input is the tank's,
 * x[i] = a[i] + decay * f[i] (the decay multiply truncates toward zero, which is what lets the
 * tail die out instead of circulating a last LSB forever), made on the way in (2026-10-21: it
 * was a stored block, mix_block, and a pass of its own), and the result lands in x[]. */
PL_KERNEL int32_t mix_ap_block_frac(int16_t *b, uint32_t mask, uint32_t t, int32_t len, int32_t slew, int32_t k,
                                    const int16_t *a, const int16_t *f, int32_t decay, int16_t *x, int n)
{
    uint32_t wi = t & mask;
    uint32_t rpos = (wi << 16) - (uint32_t)len;
    const uint32_t inc = 0x10000u - (uint32_t)slew;
    const int32_t total = n;
    while (n > 0) {
        int m = n, i;
        int16_t *wp = b + wi;
        if ((int)(mask + 1 - wi) < m)
            m = (int)(mask + 1 - wi);
        for (i = 0; i < m; i++) {
            int32_t xi = addsat(a[i], mulq15z(f[i], decay));
            uint32_t ri = (rpos >> 16) & mask;
            int32_t g = (rpos >> 8) & 255;
            int32_t z = (mul16(b[ri], 256 - g) + mul16(b[(ri + 1) & mask], g) + 128) >> 8;
            int32_t v = addsat(xi, mulq15(z, k));
            wp[i] = (int16_t)v;
            x[i] = (int16_t)subsat(z, mulq15(v, k));
            rpos += inc;
        }
        a += m;
        f += m;
        x += m;
        n -= m;
        wi = (wi + (uint32_t)m) & mask;
    }
    return len + slew * total;
}

/* Damping lowpass then decay gain, in place. */
PL_KERNEL void damp_block(lp_t *fp, int32_t c, int32_t decay, int16_t *x, int n)
{
    lp_t f = *fp;
    int i;
    for (i = 0; i < n; i++)
        x[i] = (int16_t)mulq15z(lp1(&f, x[i], c), decay);
    *fp = f;
}

/* A tank half's tail in one pass (2026-10-21): D1 read at its delay, the damping lowpass and the
 * decay, allpass 2 in place in its ring, the D2 write. Sample by sample these are rd_block,
 * damp_block, ap_block and wr_block in their order (the rings are separate, every delay is longer
 * than a block), without the three stored blocks between them. Only while neither D1 nor AP2 is
 * crossfading to a new delay; the fading blocks take the stage by stage path. The sizes are
 * constants, so the left and right halves are two instances of one inline body. */
static inline void half_tail(int16_t *L, uint32_t t, uint32_t d1dly, lp_t *fp, int32_t c, int32_t decay, uint32_t apdly,
                             uint32_t D1OFF, uint32_t D1SZ, uint32_t APOFF, uint32_t APSZ, uint32_t D2OFF, uint32_t D2SZ, int n)
{
    lp_t f = *fp;
    uint32_t r1 = (t - d1dly) & (D1SZ - 1);
    uint32_t ra = (t - apdly) & (APSZ - 1), wa = t & (APSZ - 1);
    uint32_t w2 = t & (D2SZ - 1);
    while (n > 0) {
        int m = n, i;
        if ((int)(D1SZ - r1) < m) m = (int)(D1SZ - r1);
        if ((int)(APSZ - ra) < m) m = (int)(APSZ - ra);
        if ((int)(APSZ - wa) < m) m = (int)(APSZ - wa);
        if ((int)(D2SZ - w2) < m) m = (int)(D2SZ - w2);
        {
            const int16_t *p1 = L + D1OFF + r1, *pa = L + APOFF + ra;
            int16_t *qa = L + APOFF + wa, *q2 = L + D2OFF + w2;
            for (i = 0; i < m; i++) {
                int32_t y = (int16_t)mulq15z(lp1(&f, p1[i], c), decay);
                int32_t z = pa[i];
                int32_t v = addsat(y, mulq15(z, K_DIFF2));
                qa[i] = (int16_t)v;
                q2[i] = (int16_t)subsat(z, mulq15(v, K_DIFF2));
            }
        }
        n -= m;
        r1 = (r1 + (uint32_t)m) & (D1SZ - 1);
        ra = (ra + (uint32_t)m) & (APSZ - 1);
        wa = (wa + (uint32_t)m) & (APSZ - 1);
        w2 = (w2 + (uint32_t)m) & (D2SZ - 1);
    }
    *fp = f;
}

PL_KERNEL void half_tail_l(int16_t *L, uint32_t t, uint32_t d1dly, lp_t *fp, int32_t c, int32_t decay, uint32_t apdly, int n)
{
    half_tail(L, t, d1dly, fp, c, decay, apdly, PL_OFF_D1L, PL_SZ_D1L, PL_OFF_AP2L, PL_SZ_AP2L, PL_OFF_D2L, PL_SZ_D2L, n);
}

PL_KERNEL void half_tail_r(int16_t *L, uint32_t t, uint32_t d1dly, lp_t *fp, int32_t c, int32_t decay, uint32_t apdly, int n)
{
    half_tail(L, t, d1dly, fp, c, decay, apdly, PL_OFF_D1R, PL_SZ_D1R, PL_OFF_AP2R, PL_SZ_AP2R, PL_OFF_D2R, PL_SZ_D2R, n);
}

/* acc[i] += sign * line[t + i - delay] */
PL_KERNEL void tap_block(const int16_t *b, uint32_t mask, uint32_t t, uint32_t delay, int sign, int32_t *acc, int n)
{
    uint32_t ri = (t - delay) & mask;
    while (n > 0) {
        int m = n, i;
        const int16_t *rp = b + ri;
        if ((int)(mask + 1 - ri) < m)
            m = (int)(mask + 1 - ri);
        if (sign > 0)
            for (i = 0; i < m; i++)
                acc[i] += rp[i];
        else
            for (i = 0; i < m; i++)
                acc[i] -= rp[i];
        acc += m;
        n -= m;
        ri = (ri + (uint32_t)m) & mask;
    }
}

/* All seven taps in one pass while none of them moves: acc[i] = the signed sum of the seven reads
 * (plate_tables.h lists them; the signs are fixed). Each read pointer wraps at most once per
 * block, so the block runs in pieces cut where the next pointer wraps. One pass over acc
 * instead of seven, and no zeroing pass: seven lh, six adds and one sw a sample on the RISC-V. */
PL_KERNEL void taps_block(const int16_t *L, const int32_t *tap, uint32_t t, int32_t *acc, int n)
{
    uint32_t r0 = (t - (uint32_t)tap[0]) & (PL_SZ_D1R - 1), r1 = (t - (uint32_t)tap[1]) & (PL_SZ_D1R - 1);
    uint32_t r2 = (t - (uint32_t)tap[2]) & (PL_SZ_AP2R - 1), r3 = (t - (uint32_t)tap[3]) & (PL_SZ_D2R - 1);
    uint32_t r4 = (t - (uint32_t)tap[4]) & (PL_SZ_D1L - 1), r5 = (t - (uint32_t)tap[5]) & (PL_SZ_AP2L - 1);
    uint32_t r6 = (t - (uint32_t)tap[6]) & (PL_SZ_D2L - 1);
    while (n > 0) {
        int m = n, i;
        if ((int)(PL_SZ_D1R - r0) < m) m = (int)(PL_SZ_D1R - r0);
        if ((int)(PL_SZ_D1R - r1) < m) m = (int)(PL_SZ_D1R - r1);
        if ((int)(PL_SZ_AP2R - r2) < m) m = (int)(PL_SZ_AP2R - r2);
        if ((int)(PL_SZ_D2R - r3) < m) m = (int)(PL_SZ_D2R - r3);
        if ((int)(PL_SZ_D1L - r4) < m) m = (int)(PL_SZ_D1L - r4);
        if ((int)(PL_SZ_AP2L - r5) < m) m = (int)(PL_SZ_AP2L - r5);
        if ((int)(PL_SZ_D2L - r6) < m) m = (int)(PL_SZ_D2L - r6);
        {
            const int16_t *p0 = L + PL_OFF_D1R + r0, *p1 = L + PL_OFF_D1R + r1, *p2 = L + PL_OFF_AP2R + r2;
            const int16_t *p3 = L + PL_OFF_D2R + r3, *p4 = L + PL_OFF_D1L + r4, *p5 = L + PL_OFF_AP2L + r5;
            const int16_t *p6 = L + PL_OFF_D2L + r6;
            for (i = 0; i < m; i++)
                acc[i] = p0[i] + p1[i] - p2[i] + p3[i] - p4[i] - p5[i] - p6[i];
        }
        acc += m;
        n -= m;
        r0 = (r0 + (uint32_t)m) & (PL_SZ_D1R - 1);
        r1 = (r1 + (uint32_t)m) & (PL_SZ_D1R - 1);
        r2 = (r2 + (uint32_t)m) & (PL_SZ_AP2R - 1);
        r3 = (r3 + (uint32_t)m) & (PL_SZ_D2R - 1);
        r4 = (r4 + (uint32_t)m) & (PL_SZ_D1L - 1);
        r5 = (r5 + (uint32_t)m) & (PL_SZ_AP2L - 1);
        r6 = (r6 + (uint32_t)m) & (PL_SZ_D2L - 1);
    }
}

/* Dattorro's right channel: taps 7..13 of the table, the same way (+D1L +D1L -AP2L +D2L -D1R -AP2R -D2R). */
PL_KERNEL void taps_block_r(const int16_t *L, const int32_t *tap, uint32_t t, int32_t *acc, int n)
{
    uint32_t r0 = (t - (uint32_t)tap[7]) & (PL_SZ_D1L - 1), r1 = (t - (uint32_t)tap[8]) & (PL_SZ_D1L - 1);
    uint32_t r2 = (t - (uint32_t)tap[9]) & (PL_SZ_AP2L - 1), r3 = (t - (uint32_t)tap[10]) & (PL_SZ_D2L - 1);
    uint32_t r4 = (t - (uint32_t)tap[11]) & (PL_SZ_D1R - 1), r5 = (t - (uint32_t)tap[12]) & (PL_SZ_AP2R - 1);
    uint32_t r6 = (t - (uint32_t)tap[13]) & (PL_SZ_D2R - 1);
    while (n > 0) {
        int m = n, i;
        if ((int)(PL_SZ_D1L - r0) < m) m = (int)(PL_SZ_D1L - r0);
        if ((int)(PL_SZ_D1L - r1) < m) m = (int)(PL_SZ_D1L - r1);
        if ((int)(PL_SZ_AP2L - r2) < m) m = (int)(PL_SZ_AP2L - r2);
        if ((int)(PL_SZ_D2L - r3) < m) m = (int)(PL_SZ_D2L - r3);
        if ((int)(PL_SZ_D1R - r4) < m) m = (int)(PL_SZ_D1R - r4);
        if ((int)(PL_SZ_AP2R - r5) < m) m = (int)(PL_SZ_AP2R - r5);
        if ((int)(PL_SZ_D2R - r6) < m) m = (int)(PL_SZ_D2R - r6);
        {
            const int16_t *p0 = L + PL_OFF_D1L + r0, *p1 = L + PL_OFF_D1L + r1, *p2 = L + PL_OFF_AP2L + r2;
            const int16_t *p3 = L + PL_OFF_D2L + r3, *p4 = L + PL_OFF_D1R + r4, *p5 = L + PL_OFF_AP2R + r5;
            const int16_t *p6 = L + PL_OFF_D2R + r6;
            for (i = 0; i < m; i++)
                acc[i] = p0[i] + p1[i] - p2[i] + p3[i] - p4[i] - p5[i] - p6[i];
        }
        acc += m;
        n -= m;
        r0 = (r0 + (uint32_t)m) & (PL_SZ_D1L - 1);
        r1 = (r1 + (uint32_t)m) & (PL_SZ_D1L - 1);
        r2 = (r2 + (uint32_t)m) & (PL_SZ_AP2L - 1);
        r3 = (r3 + (uint32_t)m) & (PL_SZ_D2L - 1);
        r4 = (r4 + (uint32_t)m) & (PL_SZ_D1R - 1);
        r5 = (r5 + (uint32_t)m) & (PL_SZ_AP2R - 1);
        r6 = (r6 + (uint32_t)m) & (PL_SZ_D2R - 1);
    }
}

/* The same tap while it moves from d_old to d_new. */
PL_KERNEL void tap_block_xf(const int16_t *b, uint32_t mask, uint32_t t, uint32_t d_old, uint32_t d_new, int sign, int32_t facc, int32_t *acc, int n)
{
    uint32_t ro = (t - d_old) & mask, rn = (t - d_new) & mask;
    while (n > 0) {
        int m = n, i;
        const int16_t *po = b + ro, *pn = b + rn;
        if ((int)(mask + 1 - ro) < m)
            m = (int)(mask + 1 - ro);
        if ((int)(mask + 1 - rn) < m)
            m = (int)(mask + 1 - rn);
        if (sign > 0)
            for (i = 0; i < m; i++) {
                acc[i] += blend(po[i], pn[i], facc);
                facc += PLATE_FADE_STEP;
            }
        else
            for (i = 0; i < m; i++) {
                acc[i] -= blend(po[i], pn[i], facc);
                facc += PLATE_FADE_STEP;
            }
        acc += m;
        n -= m;
        ro = (ro + (uint32_t)m) & mask;
        rn = (rn + (uint32_t)m) & mask;
    }
}

/* wet = 0.6 x each tap sum; out = dry gain x in + wet gain x wet, both channels in one pass (the
 * dry product once). Returns the block's wet peak over both. outl may be the input buffer (each
 * sample is read before it is written); outr may not. */
PL_KERNEL int32_t out_block(const int32_t *acc, const int32_t *accr, const int16_t *in, int16_t *outl, int16_t *outr, int32_t dry, int32_t wet, int n)
{
    int32_t peak = 0;
    int i;
    for (i = 0; i < n; i++) {
        int32_t wl = sat16(mul16((acc[i] + 4) >> 3, G_OUT_Q12) >> 12);  /* |acc| < 8 x 32768 */
        int32_t wr = sat16(mul16((accr[i] + 4) >> 3, G_OUT_Q12) >> 12);
        int32_t d = mul16(in[i], dry) >> 14;
        peak = maxi(peak, wl ^ (wl >> 31));                             /* |w| (or |w| - 1) */
        peak = maxi(peak, wr ^ (wr >> 31));
        outl[i] = (int16_t)addsat(d, mul16(wl, wet) >> 14);
        outr[i] = (int16_t)addsat(d, mul16(wr, wet) >> 14);
    }
    return peak;
}

/* --- the per-line choosers: plain kernel, or the crossfading one while the line moves --- */

static inline void rd_line(const plate_t *p, int i, const int16_t *b, uint32_t mask, uint32_t t, int16_t *out, int n)
{
    if (p->xf_line[i])
        rd_block_xf(b, mask, t, (uint32_t)p->dly_old[i], (uint32_t)p->dly[i], p->fade_f, out, n);
    else
        rd_block(b, mask, t, (uint32_t)p->dly[i], out, n);
}

static inline void ap_line(const plate_t *p, int i, int16_t *b, uint32_t mask, uint32_t t, int32_t k, int16_t *x, int16_t *z, int n)
{
    if (p->xf_line[i]) {
        rd_block_xf(b, mask, t, (uint32_t)p->dly_old[i], (uint32_t)p->dly[i], p->fade_f, z, n);
        ap_z_block(b, mask, t, k, z, x, n);
    } else {
        ap_block(b, mask, t, (uint32_t)p->dly[i], k, x, n);
    }
}

static inline void tap_line(const plate_t *p, int j, const int16_t *b, uint32_t mask, uint32_t t, int sign, int32_t *acc, int n)
{
    if (p->xf_tap[j])
        tap_block_xf(b, mask, t, (uint32_t)p->tap_old[j], (uint32_t)p->tap[j], sign, p->fade_f, acc, n);
    else
        tap_block(b, mask, t, (uint32_t)p->tap[j], sign, acc, n);
}

void plate_process_stereo(plate_t *p, const int16_t *buf, int16_t *outl, int16_t *outr, int n)
{
    int16_t *L = p->lines;
    const uint32_t t = p->t;
    int16_t in[PLATE_BLOCK], o2l[PLATE_BLOCK], o2r[PLATE_BLOCK], w[PLATE_BLOCK], z[PLATE_BLOCK];
    int32_t acc[PLATE_BLOCK], accr[PLATE_BLOCK];
    int i;

    if (n > PLATE_BLOCK)
        n = PLATE_BLOCK;

    in_block(&p->dc, &p->bw, buf, in, n);

    /* predelay (written first: it may be zero) */
    wr_block(L + PL_OFF_PRE, PL_SZ_PRE - 1, t, in, n);
    rd_line(p, VL_PRE, L + PL_OFF_PRE, PL_SZ_PRE - 1, t, in, n);

    /* input diffusion (the four in one pass was tried on 2026-10-21 and cost the same: the RISC-V
     * has no indexed addressing, so eight ring pointers cost an add per access) */
    ap_block(L + PL_OFF_IN1, PL_SZ_IN1 - 1, t, PL_N_IN1, K_IN12, in, n);
    ap_block(L + PL_OFF_IN2, PL_SZ_IN2 - 1, t, PL_N_IN2, K_IN12, in, n);
    ap_block(L + PL_OFF_IN3, PL_SZ_IN3 - 1, t, PL_N_IN3, K_IN34, in, n);
    ap_block(L + PL_OFF_IN4, PL_SZ_IN4 - 1, t, PL_N_IN4, K_IN34, in, n);

    /* tank: both halves' last delays are read before either half writes anything */
    rd_line(p, VL_D2L, L + PL_OFF_D2L, PL_SZ_D2L - 1, t, o2l, n);
    rd_line(p, VL_D2R, L + PL_OFF_D2R, PL_SZ_D2R - 1, t, o2r, n);

    /* left half: in + decay * right -> AP1 -> D1 -> damping, decay -> AP2 -> D2. The mix rides into
     * the modulated allpass, and the tail after D1 is one pass unless D1 or AP2 is crossfading. */
    p->len[VL_AP1L] = mix_ap_block_frac(L + PL_OFF_AP1L, PL_SZ_AP1L - 1, t, p->len[VL_AP1L], p->slew[VL_AP1L], K_DIFF1, in, o2r, p->decay, w, n);
    wr_block(L + PL_OFF_D1L, PL_SZ_D1L - 1, t, w, n);
    if (!p->xf_line[VL_D1L] && !p->xf_line[VL_AP2L]) {
        half_tail_l(L, t, (uint32_t)p->dly[VL_D1L], &p->lp_l, p->damp, p->decay, (uint32_t)p->dly[VL_AP2L], n);
    } else {
        rd_line(p, VL_D1L, L + PL_OFF_D1L, PL_SZ_D1L - 1, t, o2r, n);
        damp_block(&p->lp_l, p->damp, p->decay, o2r, n);
        ap_line(p, VL_AP2L, L + PL_OFF_AP2L, PL_SZ_AP2L - 1, t, K_DIFF2, o2r, z, n);
        wr_block(L + PL_OFF_D2L, PL_SZ_D2L - 1, t, o2r, n);
    }

    /* right half, fed by the left half's D2 as read above */
    p->len[VL_AP1R] = mix_ap_block_frac(L + PL_OFF_AP1R, PL_SZ_AP1R - 1, t, p->len[VL_AP1R], p->slew[VL_AP1R], K_DIFF1, in, o2l, p->decay, w, n);
    wr_block(L + PL_OFF_D1R, PL_SZ_D1R - 1, t, w, n);
    if (!p->xf_line[VL_D1R] && !p->xf_line[VL_AP2R]) {
        half_tail_r(L, t, (uint32_t)p->dly[VL_D1R], &p->lp_r, p->damp, p->decay, (uint32_t)p->dly[VL_AP2R], n);
    } else {
        rd_line(p, VL_D1R, L + PL_OFF_D1R, PL_SZ_D1R - 1, t, o2l, n);
        damp_block(&p->lp_r, p->damp, p->decay, o2l, n);
        ap_line(p, VL_AP2R, L + PL_OFF_AP2R, PL_SZ_AP2R - 1, t, K_DIFF2, o2l, z, n);
        wr_block(L + PL_OFF_D2R, PL_SZ_D2R - 1, t, o2l, n);
    }

    /* output: Dattorro's left channel taps into acc and his right ones into accr (plate_tables.h
     * lists them): one fused pass each, or the tap by tap passes for the few blocks in which a
     * tap is crossfading to a new delay */
    {
        int fading = 0;
        for (i = 0; i < PLATE_TAPS; i++)
            fading |= p->xf_tap[i];
        if (!fading) {
            taps_block(L, p->tap, t, acc, n);
            taps_block_r(L, p->tap, t, accr, n);
        } else {
            for (i = 0; i < n; i++)
                acc[i] = accr[i] = 0;
            tap_line(p, 0, L + PL_OFF_D1R, PL_SZ_D1R - 1, t, +1, acc, n);
            tap_line(p, 1, L + PL_OFF_D1R, PL_SZ_D1R - 1, t, +1, acc, n);
            tap_line(p, 2, L + PL_OFF_AP2R, PL_SZ_AP2R - 1, t, -1, acc, n);
            tap_line(p, 3, L + PL_OFF_D2R, PL_SZ_D2R - 1, t, +1, acc, n);
            tap_line(p, 4, L + PL_OFF_D1L, PL_SZ_D1L - 1, t, -1, acc, n);
            tap_line(p, 5, L + PL_OFF_AP2L, PL_SZ_AP2L - 1, t, -1, acc, n);
            tap_line(p, 6, L + PL_OFF_D2L, PL_SZ_D2L - 1, t, -1, acc, n);
            tap_line(p, 7, L + PL_OFF_D1L, PL_SZ_D1L - 1, t, +1, accr, n);
            tap_line(p, 8, L + PL_OFF_D1L, PL_SZ_D1L - 1, t, +1, accr, n);
            tap_line(p, 9, L + PL_OFF_AP2L, PL_SZ_AP2L - 1, t, -1, accr, n);
            tap_line(p, 10, L + PL_OFF_D2L, PL_SZ_D2L - 1, t, +1, accr, n);
            tap_line(p, 11, L + PL_OFF_D1R, PL_SZ_D1R - 1, t, -1, accr, n);
            tap_line(p, 12, L + PL_OFF_AP2R, PL_SZ_AP2R - 1, t, -1, accr, n);
            tap_line(p, 13, L + PL_OFF_D2R, PL_SZ_D2R - 1, t, -1, accr, n);
        }
    }

    p->peak = out_block(acc, accr, buf, outl, outr, p->dry, p->wet, n);
    p->t = t + (uint32_t)n;
}

void plate_process(plate_t *p, int16_t *buf, int n)
{
    int16_t r[PLATE_BLOCK];
    plate_process_stereo(p, buf, buf, r, n);
}
