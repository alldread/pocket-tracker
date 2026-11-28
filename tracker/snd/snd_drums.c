/* snd_drums.c: the nine drums. Design in snd_drums.h; ported from keeb-groovebox src/drums.c. */
#include "snd_drums.h"

const char *drum_names[N_PADS] = { "kick", "snare", "clap", "hat", "open", "tom", "rim", "perc", "crash" };
const char *drum_param_names[DRUM_PARAMS] = { "tune", "decay", "tone", "level", "pan", "send" };

static const float default_pan[N_PADS] = { 0.f, 0.f, 0.2f, -0.3f, -0.3f, 0.4f, -0.2f, 0.5f, -0.5f };
/* The kick's voicing, overridable at compile time for listening tests (docs/SOUND.md has the
 * numbers). Revoiced 2026-10-21: at 48 Hz with a 45 ms sweep nearly all of its energy sat in
 * 40..80 Hz, below what small monitors reproduce, and Ryan could not hear it; it now settles on
 * 52 Hz after a longer sweep from six times that, so the 80..320 Hz body carries about 9 dB more,
 * with a slightly longer and louder click. */
#ifndef KICK_LEVEL
#define KICK_LEVEL 0.6f      /* stock level (0.3 after the 2026-10-20 rebalance, 0.85 before it) */
#endif
#ifndef KICK_HZ
#define KICK_HZ 52.f         /* the fundamental it settles on, at tune 0.5 */
#endif
#ifndef KICK_SWEEP
#define KICK_SWEEP 6.f       /* the pitch envelope starts (1 + KICK_SWEEP) x KICK_HZ above it */
#endif
#ifndef KICK_SWEEP_S
#define KICK_SWEEP_S 0.07f   /* the pitch envelope's -60 dB time */
#endif
#ifndef KICK_CLICK_S
#define KICK_CLICK_S 0.006f  /* the noise click's -60 dB time */
#endif
#ifndef KICK_CLICK_G
#define KICK_CLICK_G 0.4f    /* the click's gain at tone 0 (tone adds 0.8) */
#endif
#ifndef KICK_DRIVE
#define KICK_DRIVE 1.0f      /* drive into the soft clip at tone 0 (tone adds 1.0) */
#endif
/* the other pads were balanced against a reference house mix (2026-10-20). The pads saturate with
 * fast_tanh_poly (the same curve, no divide) since 2026-10-21: fast_tanh's divide per sample per pad
 * was about 5% of the Pocket's CPU in the snare roll. */
static const float default_level[N_PADS] = { KICK_LEVEL, 1.0f, 0.75f, 0.9f, 0.7f, 0.6f, 0.5f, 0.45f, 0.5f };   /* clap 0.6 -> 0.75 (+2 dB) 2026-10-21, it sat under the pad */
static const float default_send[N_PADS] = { 0.05f, 0.15f, 0.3f, 0.1f, 0.15f, 0.2f, 0.2f, 0.25f, 0.3f };

float drums_default(int pad, int param)
{
    if (pad < 0 || pad >= N_PADS) return 0.5f;
    switch (param) {
    case DK_LEVEL: return default_level[pad];
    case DK_PAN: return 0.5f * (default_pan[pad] + 1.f);
    case DK_SEND: return default_send[pad];
    default: return 0.5f;
    }
}

/* tune 0..1 -> ratio over +/- one octave */
static float tune_ratio(float t) { return powf(2.f, (t - 0.5f) * 2.f); }
/* decay 0..1 -> multiplier 0.3x .. 3x */
static float decay_mul(float d) { return powf(10.f, (d - 0.5f) * 0.95f); }

/* The longest each pad rings at DECAY FF, in seconds, for its memory: the envelope's -60 dB time
 * at the knob's 3x, times 1.2 for the -70 dB end (DRUM_END), plus two blocks. The clap's envelope
 * is fixed: three bursts 10 ms apart, then 8 ms. */
static const float mem_seconds[N_PADS] = { 0.45f, 0.12f, 0.f, 0.07f, 0.55f, 0.35f, 0.03f, 0.14f, 1.3f };
#define DRUM_END 0.0003f         /* a hit is over when its envelope is under this (-70 dB) */
/* ...at the end of the 64 sample block (counted from the hit) in which it crossed: the old per
 * block check ended a hit at the end of the render block it crossed in, and the clap needs the
 * same length (its end ignores the 0.25 s tail term, which is still at -7 dB when its main
 * envelope crosses; ending on the exact sample cut it 30 samples short, -17 dB of difference).
 * Counted from the hit, every hit is the same length, so the memory can replay it. */
#define END_CHECK(cond) \
    if (cond) { \
        uint32_t at_ = pos + (uint32_t)i + 1u; \
        if (!end_at) end_at = (at_ + BLOCK - 1u) & ~(uint32_t)(BLOCK - 1); \
        if (at_ >= end_at) { cnt = i + 1; *ended = 1; break; } \
    }

void drums_init(drums_t *k, float *mem)
{
    memset(k, 0, sizeof *k);
    for (int i = 0; i < N_PADS; i++) {
        drum_t *d = &k->d[i];
        for (int p = 0; p < DRUM_PARAMS; p++) d->knob[p] = drums_default(i, p);
        d->st.rng = 0x9E3779B9u * (uint32_t)(i + 1);
        svf_init(&d->st.bp, 1000.f, 0.7f);
        d->tr = tune_ratio(d->knob[DK_TUNE]);
        d->fade = 1.f;
    }
    if (!mem) return;
    {
        const float dm_max = 2.9854f;            /* decay_mul(1) */
        uint32_t off = 0;
        for (int i = 0; i < N_PADS; i++) {
            float sec = i == PD_CLAP ? 0.04f : mem_seconds[i] * dm_max * 1.2f;
            uint32_t cap = (uint32_t)(sec * SR_F) + 2u * BLOCK;
            if (off + cap > DRUM_MEM_SAMPLES) cap = DRUM_MEM_SAMPLES - off;   /* never: the pool holds them all */
            k->mem[i].buf = mem + off;
            k->mem[i].cap = cap;
            off += cap;
        }
    }
    k->mem_on = 1;
}

void drums_mem_enable(drums_t *k, int on)
{
    k->mem_on = on && k->mem[0].buf;
    for (int i = 0; i < N_PADS; i++) k->kgen[i]++;     /* what the memory holds is not trusted across a switch */
}

/* A hit's start: the coefficients from the knobs and a fresh synthesis state. Every hit starts
 * from the same state (the filters too, since 2026-10-21), which is what lets the memory replay it. */
static void hit_start(drums_t *k, int pad)
{
    drum_t *d = &k->d[pad];
    drum_run_t *st = &d->st;
    drum_mem_t *m = &k->mem[pad];
    float tone = d->knob[DK_TONE];
    d->hit_tone = tone; d->hit_tr = d->tr;
    /* the same noise every hit: a free running generator gave each kick click a different
     * brightness (measured 4.6 dB of spread above 1 kHz) */
    st->rng = 0x9E3779B9u * (uint32_t)(pad + 1);
    float dm = decay_mul(d->knob[DK_DECAY]);
    st->env = 1.f; st->penv = 1.f; st->cenv = 1.f;
    for (int i = 0; i < 6; i++) st->ph[i] = 0.f;
    st->burst = 0; st->burst_t = 0;
    st->bp.ic1 = st->bp.ic2 = 0.f;
    st->hp.y = st->hp.xl = 0.f; st->hp2.y = st->hp2.xl = 0.f;
    st->end_at = 0;
    switch (pad) {
    case PD_KICK:
        d->env_c = decay_coef(0.45f * dm); d->penv_c = decay_coef(KICK_SWEEP_S); d->cenv_c = decay_coef(KICK_CLICK_S);
        break;
    case PD_SNARE:
        /* a tight 909 style snare: the rattle dies with the body instead of hissing past it */
        d->env_c = decay_coef(0.12f * dm); d->penv_c = decay_coef(0.03f); d->cenv_c = decay_coef(0.15f * dm);
        svf_set(&st->bp, 2000.f + tone * 2500.f, 0.5f);
        hp1_set(&st->hp, 4000.f);
        break;
    case PD_CLAP:
        d->env_c = decay_coef(0.008f); d->cenv_c = decay_coef(0.25f * dm); st->burst = 3; st->burst_t = 0;
        svf_set(&st->bp, 900.f + tone * 1600.f, 0.75f);
        break;
    case PD_HAT:
        d->env_c = decay_coef(0.07f * dm); hp1_set(&st->hp, 4500.f + tone * 5000.f); hp1_set(&st->hp2, 3000.f);
        break;
    case PD_OPEN:
        d->env_c = decay_coef(0.55f * dm); hp1_set(&st->hp, 4000.f + tone * 5000.f); hp1_set(&st->hp2, 3000.f);
        break;
    case PD_TOM:
        d->env_c = decay_coef(0.35f * dm); d->penv_c = decay_coef(0.06f);
        break;
    case PD_RIM:
        d->env_c = decay_coef(0.03f * dm); d->cenv_c = decay_coef(0.002f); hp1_set(&st->hp, 1200.f);
        svf_set(&st->bp, 1700.f + tone * 1200.f, 0.85f);
        break;
    case PD_PERC:
        d->env_c = decay_coef(0.14f * dm); svf_set(&st->bp, 1200.f * d->tr, 0.6f);
        break;
    case PD_CRASH:
        d->env_c = decay_coef(1.3f * dm); hp1_set(&st->hp, 2500.f + tone * 5000.f); hp1_set(&st->hp2, 1500.f);
        svf_set(&st->bp, 6000.f, 0.3f);
        break;
    }
    /* memory from older knobs is started over (no voice reads it any more: this hit replaces the
     * pad's one voice) */
    if (m->gen != k->kgen[pad]) { m->gen = k->kgen[pad]; m->len = 0; m->full = 0; }
    d->gen = k->kgen[pad];
    d->pos = 0;
    d->live_ok = 1;
    d->active = 1;
}

void drums_set(drums_t *k, int pad, int param, float v)
{
    if (pad < 0 || pad >= N_PADS || param < 0 || param >= DRUM_PARAMS) return;
    drum_t *d = &k->d[pad];
    v = clampf(v, 0.f, 1.f);
    if (v == d->knob[param]) return;
    d->knob[param] = v;
    /* the ratio is a powf: musl's runs on software double on the Pocket (about a thousand
     * cycles), so it is made here and not per block in drums_render */
    if (param == DK_TUNE) d->tr = tune_ratio(d->knob[DK_TUNE]);
    if (param == DK_TUNE || param == DK_DECAY || param == DK_TONE) {
        /* the sound moved: the memory is for the old knobs. A ringing hit plays on as it was
         * (DECAY always did; TUNE and TONE now too, with the memory or without) and the next hit
         * is the new sound; a hit that has not played a sample yet (a P command on the note's
         * own step) starts over with it. */
        k->kgen[pad]++;
        if (d->active && d->pos == 0) hit_start(k, pad);
    }
}

int drums_active(const drums_t *k)
{
    int n = 0;
    for (int i = 0; i < N_PADS; i++) n += k->d[i].active;
    return n;
}

void drums_hit(drums_t *k, int pad, float vel)
{
    if (pad < 0 || pad >= N_PADS) return;
    drum_t *d = &k->d[pad];
    d->vel = clampf(vel, 0.f, 1.f);
    /* the closed hat plays from alternate sides, like two hands: the top of the mix gets some
     * width (the records' air band sits at -4 dB side over mid, ours was -16; 2026-10-21) */
    d->pan_off = 0.f;
    if (pad == PD_HAT || pad == PD_OPEN) { d->flip ^= 1; d->pan_off = d->flip ? 0.6f : -0.6f; }
    d->choked = 0; d->fade = 1.f; d->fade_c = 1.f;
    hit_start(k, pad);
    /* the closed hat chokes the open one (the 808 way): a 10 ms fade on its output (it was a
     * faster envelope from here on, which the memory cannot replay; the two differ only inside
     * those 10 ms) */
    if (pad == PD_HAT && k->d[PD_OPEN].active && !k->d[PD_OPEN].choked) {
        k->d[PD_OPEN].choked = 1;
        k->d[PD_OPEN].fade_c = decay_coef(0.01f);
    }
}

static const float hat_ratios[6] = { 1.0f, 1.4829f, 1.8f, 2.5463f, 2.6341f, 3.9024f }; /* 808-ish */

/* The six metallic oscillators of the hats and the crash, a block at a time: m[i] is the sum of the
 * six squares (+1 under half a cycle, -1 past it), counted as an integer and converted once, which
 * is exactly the old running float sum of +-1. Six phases and six increments fill a third of the
 * FPU's registers, so in one loop with the filters and the output the Pocket's compiler reloaded
 * about twenty words per sample from the stack; apart they both fit (2026-10-21). */
static inline void hat_osc(float *__restrict ph, const float *__restrict inc, float *__restrict m, int n)
{
    float p0 = ph[0], p1 = ph[1], p2 = ph[2], p3 = ph[3], p4 = ph[4], p5 = ph[5];
    const float i0 = inc[0], i1 = inc[1], i2 = inc[2], i3 = inc[3], i4 = inc[4], i5 = inc[5];
    for (int i = 0; i < n; i++) {
        p0 = wrap01(p0 + i0); p1 = wrap01(p1 + i1); p2 = wrap01(p2 + i2);
        p3 = wrap01(p3 + i3); p4 = wrap01(p4 + i4); p5 = wrap01(p5 + i5);
        int c = (p0 >= 0.5f) + (p1 >= 0.5f) + (p2 >= 0.5f) + (p3 >= 0.5f) + (p4 >= 0.5f) + (p5 >= 0.5f);
        m[i] = (float)(6 - 2 * c);
    }
    ph[0] = p0; ph[1] = p1; ph[2] = p2; ph[3] = p3; ph[4] = p4; ph[5] = p5;
}

/* Synthesize up to n samples of pad p's hit into x (after its saturation, before level), from d->st,
 * and return how many: fewer when the hit ends inside, on the exact sample its envelope falls
 * under DRUM_END (the clap's once its bursts are done too); *ended says so. Every pad runs its
 * loop on locals and writes the state back after: through d-> the Pocket's compiler reloaded about
 * twenty words per sample. The arithmetic per pad is the groovebox's, in the same order; the
 * hats' oscillators and the snare's body run in passes of their own (in one loop with the rest
 * they needed more registers than the FPU has). Since 2026-10-21 the output stage is pad_out, a
 * pass over x shared with the memory's playback. */
static int pad_synth(drum_t *d, int p, float *__restrict x, int n, int *ended)
{
    drum_run_t *st = &d->st;
    const float tone = d->hit_tone, tr = d->hit_tr;
    float m[BLOCK];
    int i, cnt = n;
    const uint32_t pos = d->pos;
    uint32_t end_at = st->end_at;
    *ended = 0;
    if (p == PD_HAT || p == PD_OPEN || p == PD_CRASH) {
        float inc[6], env = st->env;
        const float env_c = d->env_c, base = 320.f * tr * (p == PD_CRASH ? 1.7f : 1.f);
        const float hy_c = st->hp.c, h2_c = st->hp2.c;
        float hy = st->hp.y, hxl = st->hp.xl, h2y = st->hp2.y, h2xl = st->hp2.xl;
        uint32_t rng = st->rng;
        for (int o = 0; o < 6; o++) inc[o] = base * hat_ratios[o] / SR_F;
        const float mg = p == PD_CRASH ? 0.16f * 0.35f : 0.16f * (1.f - tone * 0.4f);
        const float nzg = p == PD_CRASH ? 0.9f : 0.2f + tone * 0.5f;
        hat_osc(st->ph, inc, m, n);
        for (i = 0; i < n; i++) {
            float nz = frand(&rng);
            float v = m[i] * mg + nz * nzg;
            h2y = h2_c * (h2y + v - h2xl); h2xl = v;
            hy = hy_c * (hy + h2y - hxl); hxl = h2y;
            x[i] = fast_tanh_poly(hy * env * 1.8f) * 0.9f;
            env *= env_c;
            END_CHECK(env < DRUM_END)
        }
        st->env = env; st->rng = rng;
        st->hp.y = hy; st->hp.xl = hxl; st->hp2.y = h2y; st->hp2.xl = h2xl;
    } else if (p == PD_KICK) {
        float ph = st->ph[0], env = st->env, penv = st->penv, cenv = st->cenv;
        const float env_c = d->env_c, penv_c = d->penv_c, cenv_c = d->cenv_c;
        const float f0 = KICK_HZ * tr, cg = KICK_CLICK_G + tone * 0.8f, dg = KICK_DRIVE + tone * 1.0f;
        uint32_t rng = st->rng;
        for (i = 0; i < n; i++) {
            float nz = frand(&rng);
            float f = f0 * (1.f + KICK_SWEEP * penv);
            ph = wrap01(ph + f / SR_F);
            float v = fsin01(ph) * env;
            v += nz * cenv * cg;
            x[i] = fast_tanh_poly(v * dg);   /* gentler drive: the old 1.95x at mid tone flattened the kick into a block */
            penv *= penv_c; cenv *= cenv_c;
            env *= env_c;
            END_CHECK(env < DRUM_END)
        }
        st->ph[0] = ph; st->env = env; st->penv = penv; st->cenv = cenv; st->rng = rng;
    } else if (p == PD_SNARE) {
        /* the body first (two sines on their own registers), then the rattle: in one loop they
         * needed more registers than the FPU has (the compiler reloaded fourteen words a sample) */
        float ph0 = st->ph[0], ph1 = st->ph[1], env = st->env, penv = st->penv;
        const float env_c = d->env_c, penv_c = d->penv_c;
        const float f0 = 180.f * tr, f1 = 330.f * tr;
        for (i = 0; i < n; i++) {
            ph0 = wrap01(ph0 + f0 * (1.f + 0.5f * penv) / SR_F);
            ph1 = wrap01(ph1 + f1 * (1.f + 0.5f * penv) / SR_F);
            m[i] = (fsin01(ph0) * 0.65f + fsin01(ph1) * 0.35f) * env;
            penv *= penv_c;
            env *= env_c;
            END_CHECK(env < DRUM_END)
        }
        st->ph[0] = ph0; st->ph[1] = ph1; st->env = env; st->penv = penv;
        float cenv = st->cenv;
        const float cenv_c = d->cenv_c;
        const float bg = 1.f - tone * 0.4f, ng = 0.55f + tone * 0.6f;
        float ic1 = st->bp.ic1, ic2 = st->bp.ic2;
        const float a1 = st->bp.a1, a2 = st->bp.a2, a3 = st->bp.a3;
        float hy = st->hp.y, hxl = st->hp.xl;
        const float hc = st->hp.c;
        uint32_t rng = st->rng;
        for (i = 0; i < cnt; i++) {
            float nz = frand(&rng);
            /* the rattle: band passed noise for the crack plus a little high passed sizzle
             * (raw white noise read as harsh fizz on the Pocket's speaker). The band pass is
             * svf_tick's arithmetic in its order (v1 is the band pass output). */
            float v3 = nz - ic2;
            float v1 = a1 * ic1 + a2 * v3;
            float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.f * v1 - ic1;
            ic2 = 2.f * v2 - ic2;
            hy = hc * (hy + nz - hxl); hxl = nz;
            float noise = (v1 * 1.3f + hy * 0.45f) * cenv;
            float v = m[i] * bg + noise * ng;
            x[i] = fast_tanh_poly(v * 1.2f);
            cenv *= cenv_c;
        }
        st->cenv = cenv; st->rng = rng;
        st->bp.ic1 = ic1; st->bp.ic2 = ic2; st->hp.y = hy; st->hp.xl = hxl;
    } else if (p == PD_CLAP) {
        float env = st->env, cenv = st->cenv;
        const float env_c = d->env_c, cenv_c = d->cenv_c;
        int burst = st->burst, burst_t = st->burst_t;
        float ic1 = st->bp.ic1, ic2 = st->bp.ic2;
        const float a1 = st->bp.a1, a2 = st->bp.a2, a3 = st->bp.a3;
        uint32_t rng = st->rng;
        for (i = 0; i < n; i++) {
            float nz = frand(&rng);
            /* three bursts 10 ms apart, then a tail */
            if (burst > 0) {
                burst_t++;
                if (burst_t >= (int)(0.010f * SR_F)) { burst_t = 0; burst--; env = 1.f; }
            }
            float v3 = nz - ic2;
            float v1 = a1 * ic1 + a2 * v3;
            float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.f * v1 - ic1;
            ic2 = 2.f * v2 - ic2;
            float v = v1 * 2.2f * (env + cenv * 0.5f);
            x[i] = fast_tanh_poly(v);
            cenv *= cenv_c;
            env *= env_c;
            END_CHECK(env < DRUM_END && burst == 0)
        }
        st->env = env; st->cenv = cenv; st->burst = burst; st->burst_t = burst_t; st->rng = rng;
        st->bp.ic1 = ic1; st->bp.ic2 = ic2;
    } else if (p == PD_TOM) {
        float ph = st->ph[0], env = st->env, penv = st->penv;
        const float env_c = d->env_c, penv_c = d->penv_c, f0 = 120.f * tr;
        uint32_t rng = st->rng;
        for (i = 0; i < n; i++) {
            float nz = frand(&rng);
            float f = f0 * (1.f + 1.3f * penv);
            ph = wrap01(ph + f / SR_F);
            float v = (fsin01(ph) + nz * tone * 0.25f) * env;
            x[i] = fast_tanh_poly(v * 1.4f);
            penv *= penv_c;
            env *= env_c;
            END_CHECK(env < DRUM_END)
        }
        st->ph[0] = ph; st->env = env; st->penv = penv; st->rng = rng;
    } else if (p == PD_RIM) {
        float ph = st->ph[0], env = st->env, cenv = st->cenv;
        const float env_c = d->env_c, cenv_c = d->cenv_c, inc = 480.f * tr / SR_F;
        float ic1 = st->bp.ic1, ic2 = st->bp.ic2;
        const float a1 = st->bp.a1, a2 = st->bp.a2, a3 = st->bp.a3;
        float hy = st->hp.y, hxl = st->hp.xl;
        const float hc = st->hp.c;
        uint32_t rng = st->rng;
        for (i = 0; i < n; i++) {
            float nz = frand(&rng);
            ph = wrap01(ph + inc);
            float v0 = nz * cenv * 4.f + sq01(ph) * 0.3f;
            float v3 = v0 - ic2;
            float v1 = a1 * ic1 + a2 * v3;
            float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.f * v1 - ic1;
            ic2 = 2.f * v2 - ic2;
            float v = (v1 * 1.8f + fsin01(ph) * 0.25f) * env;
            hy = hc * (hy + v - hxl); hxl = v;
            x[i] = fast_tanh_poly(hy * 2.f);
            cenv *= cenv_c;
            env *= env_c;
            END_CHECK(env < DRUM_END)
        }
        st->ph[0] = ph; st->env = env; st->cenv = cenv; st->rng = rng;
        st->bp.ic1 = ic1; st->bp.ic2 = ic2; st->hp.y = hy; st->hp.xl = hxl;
    } else { /* PD_PERC */
        float ph0 = st->ph[0], ph1 = st->ph[1], env = st->env;
        const float env_c = d->env_c;
        const float inc0 = 587.f * tr / SR_F, inc1 = 845.f * tr * (1.f + (tone - 0.5f) * 0.3f) / SR_F;
        float ic1 = st->bp.ic1, ic2 = st->bp.ic2;
        const float a1 = st->bp.a1, a2 = st->bp.a2, a3 = st->bp.a3;
        uint32_t rng = st->rng;
        for (i = 0; i < n; i++) {
            float nz = frand(&rng); (void)nz;   /* the generator keeps stepping, as it always did */
            ph0 = wrap01(ph0 + inc0);
            ph1 = wrap01(ph1 + inc1);
            float v0 = (sq01(ph0) + sq01(ph1)) * 0.5f;
            float v3 = v0 - ic2;
            float v1 = a1 * ic1 + a2 * v3;
            float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.f * v1 - ic1;
            ic2 = 2.f * v2 - ic2;
            x[i] = fast_tanh_poly((v1 * 2.5f) * env);
            env *= env_c;
            END_CHECK(env < DRUM_END)
        }
        st->ph[0] = ph0; st->ph[1] = ph1; st->env = env; st->rng = rng;
        st->bp.ic1 = ic1; st->bp.ic2 = ic2;
    }
    st->end_at = end_at;
    return cnt;
}

/* The output stage of every hit, synthesized or played back: level x velocity, pan, the plate
 * send and the peak (the arithmetic of the old per pad PAD_OUT). Returns the peak. */
static float pad_out(const float *__restrict x, int n, float lvl, float pl, float pr, float sn,
                     float *__restrict l, float *__restrict r, float *__restrict send)
{
    float pk = 0.f;
    for (int i = 0; i < n; i++) {
        float v = x[i] * lvl;
        l[i] += v * pl; r[i] += v * pr;
        send[i] += v * sn;
        float a = fabsf(v); if (a > pk) pk = a;
    }
    return pk;
}

/* The same under the choke's fade (the open hat after a closed one): rare and short */
static float pad_out_fade(const float *__restrict x, int n, float lvl, float pl, float pr, float sn, float *fade, float fade_c,
                          float *__restrict l, float *__restrict r, float *__restrict send)
{
    float pk = 0.f, f = *fade;
    for (int i = 0; i < n; i++) {
        float v = x[i] * f * lvl;
        f *= fade_c;
        l[i] += v * pl; r[i] += v * pr;
        send[i] += v * sn;
        float a = fabsf(v); if (a > pk) pk = a;
    }
    *fade = f;
    return pk;
}

void drums_render(drums_t *k, float *__restrict l, float *__restrict r, float *__restrict send, int n)
{
    float peak = 0.f;
    float x[BLOCK];
    if (n > BLOCK) n = BLOCK;
    for (int p = 0; p < N_PADS; p++) {
        drum_t *d = &k->d[p];
        drum_mem_t *mem = &k->mem[p];
        if (!d->active) continue;
        float lvl = d->knob[DK_LEVEL] * d->vel;
        float pan = clampf(d->knob[DK_PAN] * 2.f - 1.f + d->pan_off, -1.f, 1.f);
        float pl = sqrtf(0.5f * (1.f - pan)), pr = sqrtf(0.5f * (1.f + pan));
        float sn = d->knob[DK_SEND], pk = 0.f;
        int i = 0;
        while (i < n && d->active) {
            const float *src;
            int c = n - i, ended = 0;
            if (k->mem_on && d->pos < mem->len && d->gen == mem->gen) {
                /* played back from the pad's memory */
                if ((uint32_t)c > mem->len - d->pos) c = (int)(mem->len - d->pos);
                src = mem->buf + d->pos;
                d->live_ok = 0;
                if (mem->full && d->pos + (uint32_t)c == mem->len) ended = 1;
            } else {
                /* synthesized: from the memory's saved state when the playback just ran out */
                if (!d->live_ok) { d->st = mem->snap; d->live_ok = 1; }
                c = pad_synth(d, p, x, c, &ended);
                src = x;
                /* kept when this hit is the memory's own sound, at its end, and untouched */
                if (k->mem_on && d->gen == mem->gen && d->gen == k->kgen[p] && !d->choked && !mem->full &&
                    d->pos == mem->len && mem->len + (uint32_t)c <= mem->cap) {
                    memcpy(mem->buf + mem->len, x, sizeof(float) * (size_t)c);
                    mem->len += (uint32_t)c;
                    if (ended) mem->full = 1; else mem->snap = d->st;
                }
            }
            float pc = d->choked ? pad_out_fade(src, c, lvl, pl, pr, sn, &d->fade, d->fade_c, l + i, r + i, send + i)
                                 : pad_out(src, c, lvl, pl, pr, sn, l + i, r + i, send + i);
            if (pc > pk) pk = pc;
            d->pos += (uint32_t)c;
            i += c;
            if (ended || (d->choked && d->fade < DRUM_END)) d->active = 0;
        }
        d->peak = pk;
        if (pk > peak) peak = pk;
    }
    k->bus_peak = peak;
}
