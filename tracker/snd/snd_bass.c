/* snd_bass.c: the Minimoog-style bass. Design in snd_bass.h; ported from keeb-groovebox src/bass.c. */
#include "snd_bass.h"

const char *bass_param_names[BASS_PARAMS] = {
    "cutoff", "res", "env", "decay", "glide", "sub", "wave", "drive", "level", "send", "chorus"
};
static const float bass_defaults[BASS_PARAMS] = {
    0.55f, 0.35f, 0.5f, 0.4f, 0.f, 0.4f, 0.25f, 0.3f, 1.0f, 0.1f, 0.f
};

/* ---------- oscillators: polyBLEP saw and pulse (Valimaki / Pekonen) ---------- */

/* idt = 1/dt, computed once per block: a multiply instead of a divide per edge sample */
static inline float polyblep_i(float t, float dt, float idt)
{
    if (t < dt) { t *= idt; return t + t - t * t - 1.f; }
    if (t > 1.f - dt) { t = (t - 1.f) * idt; return t * t + t + t + 1.f; }
    return 0.f;
}

static inline float osc_pulse_i(float t, float dt, float idt, float pw)
{
    float v = t < pw ? 1.f : -1.f;
    v += polyblep_i(t, dt, idt);
    float t2 = t - pw; if (t2 < 0.f) t2 += 1.f;
    v -= polyblep_i(t2, dt, idt);
    return v;
}

/* wave knob: 0 saw, 0.5 square, 1 narrow pulse. The knob is tested once per block in bass_render
 * (2026-10-21: a branch per sample inside the loop kept the compiler from overlapping work) and
 * the two halves are these: */
static inline float osc_saw_mix_i(float t, float dt, float idt, float m)   /* wave < 0.5: m = wave * 2 */
{
    return (2.f * t - 1.f - polyblep_i(t, dt, idt)) * (1.f - m) + osc_pulse_i(t, dt, idt, 0.5f) * m;
}
/* wave >= 0.5: pw = 0.5 - (wave - 0.5) * 0.84, 0.5 .. 0.08: osc_pulse_i(t, dt, idt, pw) */

/* ---------- the ladder (Huovilainen 2004, as in the MoogLadders collection), run inline in bass_render ---------- */

/* Returns the "tune" coefficient for a cutoff; resq is set on b. */
static float ladder_coef(bass_t *b, float hz, float res)
{
    hz = clampf(hz, 20.f, 16000.f);
    float fc = hz / SR_F;
    float f = fc * 0.5f;                       /* half steps */
    float fc2 = fc * fc, fc3 = fc2 * fc;
    float fcr = 1.8730f * fc3 + 0.4955f * fc2 - 0.6490f * fc + 0.9988f;
    float acr = -3.9364f * fc2 + 1.8409f * fc + 0.9968f;
    b->resq = 4.f * res * acr;
    return 1.f - fast_expf(-TWO_PI * f * fcr);   /* per block: the float only exp (snd_common.h) */
}

/* 2 = Huovilainen's 2x oversampling (the groovebox). The ladder is the costliest thing in snd/
 * (10 fast_tanh divides per output sample at 2x); if the first hardware build shows the bass over
 * its 400 cycle budget, 1 halves it at the price of a slightly less accurate cutoff up high. */
#ifndef BASS_OVERSAMPLE
#define BASS_OVERSAMPLE 1
#endif


/* ---------- ranges ---------- */

float bass_cutoff_hz(const bass_t *b) { return 30.f * powf(333.f, b->knob[BK_CUTOFF]); }    /* 30 Hz .. 10 kHz */
float bass_decay_sec(const bass_t *b) { return 0.025f * powf(100.f, b->knob[BK_DECAY]); }   /* 25 ms .. 2.5 s */
float bass_glide_ms(const bass_t *b) { return b->knob[BK_GLIDE] * b->knob[BK_GLIDE] * 600.f; } /* 0 .. 600 ms */

/* ---------- notes ---------- */

float bass_default(int param) { return (param >= 0 && param < BASS_PARAMS) ? bass_defaults[param] : 0.5f; }

/* The knob derived values the block needs: the same expressions bass_render used to evaluate
 * every block, now only after a knob moved (once per block at most, however many knobs an
 * instrument load sets). */
static void bass_update(bass_t *b)
{
    const float res_k = b->knob[BK_RES];
    b->c_dirty = 0;
    float dec_t = bass_decay_sec(b);
    b->c_d_c = expf(-4.6f / (dec_t * SR_F));                  /* reaches 1% at the decay time */
    b->c_gl_ms = bass_glide_ms(b);
    b->c_drive_g = 0.25f * powf(2.f, b->knob[BK_DRIVE] * 4.5f);  /* 0.25 .. 5.6 into the ladder */
    /* 0.7 is the voicing; the demo's level lives in its instrument bytes (2026-10-21: this went to
     * 1.3 for a day while the song's bass bytes were not reaching the engine at load) */
    b->c_out_g = 0.7f / sqrtf(0.3f + b->c_drive_g) * b->knob[BK_LEVEL] * (1.f + 0.6f * res_k);
    b->c_base_hz = bass_cutoff_hz(b);
}

void bass_init(bass_t *b)
{
    memset(b, 0, sizeof *b);
    for (int i = 0; i < BASS_PARAMS; i++) b->knob[i] = bass_defaults[i];
    b->midi_cur = b->midi_target = 36.f;
    hp1_set(&b->dc, 12.f);
    b->c_hz_midi = -1000.f;
    bass_update(b);
}

void bass_set(bass_t *b, int param, float v)
{
    if (param < 0 || param >= BASS_PARAMS) return;
    b->knob[param] = clampf(v, 0.f, 1.f);
    b->c_dirty = 1;
}

static void retrigger(bass_t *b)
{
    b->fstage = 1; b->astage = 1;
    /* a Moog retriggers from wherever the envelope is, no click */
}

void bass_note_on(bass_t *b, int midi, float vel)
{
    (void)vel;
    for (int i = 0; i < b->n_held; i++) if (b->held[i] == midi) { /* already held: move to the top */
        for (int k = i; k < b->n_held - 1; k++) b->held[k] = b->held[k + 1];
        b->n_held--; break;
    }
    if (b->n_held == BS_HELD) { for (int k = 0; k < BS_HELD - 1; k++) b->held[k] = b->held[k + 1]; b->n_held--; }
    b->held[b->n_held++] = midi;
    b->midi_target = (float)midi;
    if (!b->gate) {
        retrigger(b);
        if (b->knob[BK_GLIDE] <= 0.001f) b->midi_cur = b->midi_target;
    }
    /* legato (another note still held): glide only, single trigger like the original */
    b->gate = 1; b->active = 1;
}

void bass_note_off(bass_t *b, int midi)
{
    int found = -1;
    for (int i = 0; i < b->n_held; i++) if (b->held[i] == midi) { found = i; break; }
    if (found < 0) return;
    for (int k = found; k < b->n_held - 1; k++) b->held[k] = b->held[k + 1];
    b->n_held--;
    if (b->n_held > 0) { b->midi_target = (float)b->held[b->n_held - 1]; return; }
    b->gate = 0;
    b->fstage = 3; b->astage = 3;
}

void bass_all_off(bass_t *b)
{
    b->n_held = 0; b->gate = 0; b->fstage = 3; b->astage = 3;
}

/* ---------- render ---------- */

void bass_render(bass_t *b, float *out, int n)
{
    if (!b->active) return;
    if (n > BLOCK) n = BLOCK;
    if (b->c_dirty) bass_update(b);
    const float res_k = b->knob[BK_RES], wave = b->knob[BK_WAVE], sub = b->knob[BK_SUB];
    /* envelope coefficients (the constant ones fold at compile time; d_c comes from bass_update) */
    float a_c = 1.f - expf(-1.f / (0.0015f * SR_F));          /* 1.5 ms attack */
    float d_c = b->c_d_c;                                     /* reaches 1% at the decay time */
    float r_c = expf(-4.6f / (0.06f * SR_F));                 /* 60 ms release */
    const float a_sus = 0.7f;                                 /* amp holds at -3 dB while the key is down */
    /* glide, stepped once per block */
    float gl_ms = b->c_gl_ms;
    float g_c = gl_ms < 0.5f ? 1.f : 1.f - expf(-(float)n / (gl_ms * 0.001f * SR_F));
    b->midi_cur += (b->midi_target - b->midi_cur) * g_c;
    /* the pitch: one powf, only when the note (or the glide, or the bend) moved it */
    float midi = b->midi_cur + b->bend;
    if (midi != b->c_hz_midi) { b->c_hz_midi = midi; b->c_hz = midi2hz(midi); }
    float hz = b->c_hz;
    float dt = hz / SR_F;
    /* oscillator shape */
    const float detune = 1.004053f;                           /* 2^(7/1200): osc 2 seven cents up */
    float drive_g = b->c_drive_g;                             /* 0.25 .. 5.6 into the ladder */
    float out_g = b->c_out_g;
    float base_hz = b->c_base_hz;
    float env_oct = b->knob[BK_ENV] * 7.f;                    /* up to seven octaves of sweep */
    float res = res_k * 1.05f;
    float in_g = drive_g * (1.f + 0.5f * res);
    /* filter: base cutoff, a third of key tracking, the envelope in octaves; coefficient once per
     * block, interpolated from the last block's value so a fast sweep still moves smoothly */
    float cut = base_hz * fast_exp2f(env_oct * b->fenv + (b->midi_cur - 36.f) / 36.f);
    float tune_new = ladder_coef(b, cut, res);
    float tune_old = b->tune > 0.f ? b->tune : tune_new;
    float tune_step = (tune_new - tune_old) / (float)n;
    b->tune = tune_old;
    b->cur_hz = cut;
    /* The whole voice runs on locals and is written back after the block: through b-> every
     * store to out[] forced the compiler to reload all of the state (it may alias), which on the
     * Pocket's FPU made the bass a third of the CPU. The arithmetic is the same as ladder_tick()
     * at BASS_OVERSAMPLE 1.
     * Three loops since 2026-10-21, each on its own registers (together they wanted about forty
     * and the compiler reloaded the constant 1.0 six times a sample from memory): the envelopes
     * into ae[], the oscillators into xs[] with the wave knob tested once, then the ladder, which
     * is the one serial chain, with nothing else in its way. Every expression is the one the
     * single loop evaluated, in the same order, so the output is bit for bit the same. */
    float ae[BLOCK], xs[BLOCK];
    float aenv = b->aenv, fenv = b->fenv;
    int astage = b->astage, fstage = b->fstage;
    for (int i = 0; i < n; i++) {
        if (astage == 1) { aenv += (1.15f - aenv) * a_c; if (aenv >= 1.f) { aenv = 1.f; astage = 2; } }
        else if (astage == 2) aenv = a_sus + (aenv - a_sus) * d_c;
        else if (astage == 3) aenv *= r_c;
        if (fstage == 1) { fenv += (1.15f - fenv) * a_c; if (fenv >= 1.f) { fenv = 1.f; fstage = 2; } }
        else if (fstage == 2) fenv *= d_c;
        else if (fstage == 3) fenv *= r_c;
        ae[i] = aenv;
    }
    {
        float ph1 = b->ph1, ph2 = b->ph2, phs = b->ph_sub;
        const float dt2 = dt * detune, dts = dt * 0.5f;
        const float idt = 1.f / dt, idt2 = 1.f / dt2, idts = 1.f / dts;
        const float subg = sub * 0.9f;
        if (wave < 0.5f) {
            const float m = wave * 2.f;
            for (int i = 0; i < n; i++) {
                float o1 = osc_saw_mix_i(ph1, dt, idt, m);
                float o2 = osc_saw_mix_i(ph2, dt2, idt2, m);
                float os = osc_pulse_i(phs, dts, idts, 0.5f);
                ph1 += dt; if (ph1 >= 1.f) ph1 -= 1.f;
                ph2 += dt2; if (ph2 >= 1.f) ph2 -= 1.f;
                phs += dts; if (phs >= 1.f) phs -= 1.f;
                xs[i] = ((o1 + o2) * 0.5f + os * subg) * in_g;
            }
        } else {
            const float pw = 0.5f - (wave - 0.5f) * 0.84f;   /* 0.5 .. 0.08 */
            for (int i = 0; i < n; i++) {
                float o1 = osc_pulse_i(ph1, dt, idt, pw);
                float o2 = osc_pulse_i(ph2, dt2, idt2, pw);
                float os = osc_pulse_i(phs, dts, idts, 0.5f);
                ph1 += dt; if (ph1 >= 1.f) ph1 -= 1.f;
                ph2 += dt2; if (ph2 >= 1.f) ph2 -= 1.f;
                phs += dts; if (phs >= 1.f) phs -= 1.f;
                xs[i] = ((o1 + o2) * 0.5f + os * subg) * in_g;
            }
        }
        b->ph1 = ph1; b->ph2 = ph2; b->ph_sub = phs;
    }
    float tune = b->tune;
    const float resq = b->resq;
    float d0 = b->dl[0], d1 = b->dl[1], d2 = b->dl[2], d3 = b->dl[3], d4 = b->dl[4], d5 = b->dl[5];
    float t0 = b->th[0], t1 = b->th[1], t2 = b->th[2];
    float hy = b->dc.y, hxl = b->dc.xl;
    const float hc = b->dc.c;
    for (int i = 0; i < n; i++) {
        float x = xs[i];
        tune += tune_step;
        /* the ladder (Huovilainen), one pass */
        d0 = d0 + tune * (fast_sat(x - resq * d5) - t0);
        t0 = fast_sat(d0);
        d1 = d1 + tune * (t0 - t1);
        t1 = fast_sat(d1);
        d2 = d2 + tune * (t1 - t2);
        t2 = fast_sat(d2);
        d3 = d3 + tune * (t2 - fast_sat(d3));
        d5 = (d3 + d4) * 0.5f;
        d4 = d3;
        /* DC blocker, level */
        hy = hc * (hy + d5 - hxl); hxl = d5;
        out[i] += hy * out_g * ae[i];
    }
    b->aenv = aenv; b->fenv = fenv; b->astage = astage; b->fstage = fstage;
    b->dl[0] = b->st[0] = d0; b->dl[1] = b->st[1] = d1; b->dl[2] = b->st[2] = d2; b->dl[3] = b->st[3] = d3;
    b->dl[4] = d4; b->dl[5] = d5;
    b->th[0] = t0; b->th[1] = t1; b->th[2] = t2;
    b->dc.y = hy; b->dc.xl = hxl;
    b->tune = tune_new;
    if (!b->gate && b->aenv < 0.0005f) {
        b->active = 0; b->aenv = 0.f; b->fenv = 0.f; b->astage = b->fstage = 0;
        /* quiet the ladder so the next note starts from rest */
        memset(b->st, 0, sizeof b->st); memset(b->dl, 0, sizeof b->dl); memset(b->th, 0, sizeof b->th);
    }
}
