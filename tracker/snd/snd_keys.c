/* snd_keys.c: the CPU keys. Design in snd_keys.h. */
#include "snd_keys.h"

const char *keys_param_names[KEYS_PARAMS] = {
    "table", "morph", "unison", "tone", "env", "cutoff", "res", "level", "send", "chorus", "engine"
};
/* engine 1 = the hardware keys on the Pocket's sample mixer (pt_snd.c falls back to the CPU engine
 * when the mixer is missing): the CPU engine plus the chorus it feeds cost about 40% of the CPU on
 * the Pocket, enough to starve the audio the moment a scene brought the keys in */
static const float keys_defaults[KEYS_PARAMS] = {
    0.f, 0.f, 0.3f, 1.f, 0.35f, 0.8f, 0.15f, 0.9f, 0.2f, 0.5f, 1.f
};

static void env_coefs(keys_voice_t *v, float e)
{
    /* e = 0: plucky (1 ms, 200 ms, 0.25, 80 ms). e = 1: pad (600 ms, 1 s, 1.0, 1.9 s). */
    float a_ms = 1.f + e * e * 600.f;
    float d_ms = 200.f + e * 800.f;
    float r_ms = 80.f + e * e * 1800.f;
    v->a = 1.f - expf(-1.f / (a_ms * 0.001f * SR_F));
    v->d = 1.f - expf(-1.f / (d_ms * 0.001f * SR_F));
    v->r = 1.f - expf(-1.f / (r_ms * 0.001f * SR_F));
    v->s = 0.25f + 0.75f * e;
}

float keys_default(int param) { return (param >= 0 && param < KEYS_PARAMS) ? keys_defaults[param] : 0.5f; }

void keys_init(keys_t *s, const void *wtblock, uint8_t *builtin)
{
    memset(s, 0, sizeof *s);
    for (int i = 0; i < KEYS_PARAMS; i++) s->knob[i] = keys_defaults[i];
    wt_init(&s->wt, wtblock);
    if (!s->wt.valid && builtin) {
        keys_builtin_block(builtin);
        wt_attach(&s->wt, builtin);
    }
    svf_init(&s->filt, 8000.f, s->knob[KK_RES]);
    s->filt_hz = 8000.f; s->filt_res = s->knob[KK_RES];
}

int keys_attach(keys_t *s, const void *wtblock)
{
    wt_engine_t probe;
    wt_init(&probe, wtblock);
    if (!probe.valid) return 0;
    wt_attach(&s->wt, wtblock);
    for (int i = 0; i < WT_VOICES; i++) s->wt.morph[i].key = WT_KEY_NONE; /* the cache held the old block's frames */
    return 1;
}

void keys_set(keys_t *s, int param, float v)
{
    if (param < 0 || param >= KEYS_PARAMS) return;
    s->knob[param] = clampf(v, 0.f, 1.f);
}

static uint32_t inc_for(float midi)
{
    float hz = midi2hz(midi);
    float cyc = hz / SR_F;                 /* cycles per sample, < 0.5 */
    if (cyc > 0.49f) cyc = 0.49f;
    return (uint32_t)(cyc * 4294967296.f);
}

int keys_note_on(keys_t *s, int id, float midi, float vel)
{
    int best = -1; uint32_t oldest = 0xFFFFFFFFu;
    for (int i = 0; i < KEYS_VOICES; i++) {
        if (!s->v[i].active) { best = i; break; }
    }
    if (best < 0) {
        /* steal: prefer a releasing voice, else the oldest */
        for (int i = 0; i < KEYS_VOICES; i++) {
            uint32_t a = s->v[i].age + (s->v[i].stage == 4 ? 0u : 0x40000000u);
            if (a < oldest) { oldest = a; best = i; }
        }
    }
    keys_voice_t *v = &s->v[best];
    v->active = 1; v->id = id; v->midi = midi; v->vel = clampf(vel, 0.f, 1.f); v->bend = 0.f;
    v->inc = inc_for(midi);
    v->stage = 1; v->env = 0.f; v->age = s->age_counter++;
    env_coefs(v, s->knob[KK_ENV]);
    wt_note_on_voice(&s->wt, best);
    return best;
}

void keys_note_off(keys_t *s, int id)
{
    for (int i = 0; i < KEYS_VOICES; i++)
        if (s->v[i].active && s->v[i].id == id && s->v[i].stage != 4) s->v[i].stage = 4;
}

void keys_all_off(keys_t *s, int hard)
{
    for (int i = 0; i < KEYS_VOICES; i++) {
        if (hard) { s->v[i].active = 0; s->v[i].stage = 0; }
        else if (s->v[i].active) s->v[i].stage = 4;
    }
}

int keys_any_active(const keys_t *s)
{
    int n = 0;
    for (int i = 0; i < KEYS_VOICES; i++) n += s->v[i].active;
    return n;
}

void keys_bend(keys_t *s, int id, float semis)
{
    for (int i = 0; i < KEYS_VOICES; i++)
        if (s->v[i].active && s->v[i].id == id && s->v[i].bend != semis) {
            s->v[i].bend = semis;
            s->v[i].inc = inc_for(s->v[i].midi + semis);
        }
}

void keys_render(keys_t *s, float *out, int n)
{
    float mix[BLOCK];
    int16_t vbuf[BLOCK];
    int32_t inc[BLOCK];
    int16_t params[4];
    int count = 0;
    if (n > BLOCK) n = BLOCK;
    params[0] = (int16_t)(clampf(s->knob[KK_TABLE], 0.f, 0.9999f) * 32767.f);
    params[1] = (int16_t)(s->knob[KK_MORPH] * 32767.f);
    params[2] = (int16_t)(s->knob[KK_UNISON] * 32767.f);
    params[3] = (int16_t)(s->knob[KK_TONE] * 32767.f);
    memset(mix, 0, sizeof(float) * (size_t)n);

    for (int i = 0; i < KEYS_VOICES; i++) {
        keys_voice_t *v = &s->v[i];
        if (!v->active) continue;
        count++;
        for (int k = 0; k < n; k++) inc[k] = (int32_t)v->inc;
        wt_render_voice(&s->wt, i, inc, params, vbuf, n);
        float g = v->vel / 32768.f;
        for (int k = 0; k < n; k++) {
            switch (v->stage) {
            case 1: v->env += v->a * (1.2f - v->env); if (v->env >= 1.f) { v->env = 1.f; v->stage = 2; } break;
            case 2: v->env += v->d * (v->s - v->env); if (v->env - v->s < 0.001f) v->stage = 3; break;
            case 3: break;
            case 4: v->env += v->r * (0.f - v->env); break;
            default: break;
            }
            mix[k] += (float)vbuf[k] * g * v->env;
        }
        if (v->stage == 4 && v->env < 0.0005f) { v->active = 0; v->stage = 0; }
    }
    s->active_count = count;
    if (!count) return;

    /* the track filter: coefficients only when a knob moved (tanf is not free) */
    float hz = 200.f * powf(90.f, s->knob[KK_CUTOFF]);
    if (hz != s->filt_hz || s->knob[KK_RES] != s->filt_res) {
        s->filt_hz = hz; s->filt_res = s->knob[KK_RES];
        svf_set(&s->filt, hz, s->filt_res);
    }
    float lvl = s->knob[KK_LEVEL];
    for (int k = 0; k < n; k++) out[k] += svf_tick(&s->filt, mix[k], 0, 0) * lvl;
}

/* ---------- the built-in basic table ----------
 * The same recipe as tools/gen_wavetables.py table_basic(): five shapes defined by their harmonic
 * series, each normalised to a peak of 1 from its full (level 0) series, crossfaded over 32 frames
 * in four segments; level L keeps harmonics 1 .. max(1, 127 >> L). Init only, so sinf is fine here. */

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* shape s (0 sine, 1 tri, 2 saw, 3 square, 4 pulse 10%) with harmonics 1..keep into w[256] */
static void shape_frame(int s, int keep, float *w)
{
    const float duty = 0.1f;
    for (int i = 0; i < 256; i++) w[i] = 0.f;
    for (int k = 1; k <= keep; k++) {
        float a = 0.f, ph = 0.f;
        float kf = (float)k;
        switch (s) {
        case 0: a = (k == 1) ? 1.f : 0.f; break;
        case 1: a = (k & 1) ? 8.f / (PI_F * PI_F * kf * kf) * ((((k - 1) / 2) & 1) ? -1.f : 1.f) : 0.f; break;
        case 2: a = 2.f / (PI_F * kf) * ((k & 1) ? 1.f : -1.f); break;
        case 3: a = (k & 1) ? 4.f / (PI_F * kf) : 0.f; break;
        default: a = 4.f / (PI_F * kf) * sinf(PI_F * kf * duty); ph = -PI_F * kf * duty; break;
        }
        if (a == 0.f) continue;
        for (int i = 0; i < 256; i++) {
            float t = ((float)i + 0.5f) / 256.f;
            w[i] += a * sinf(TWO_PI * kf * t + ph);
        }
    }
}

void keys_builtin_block(uint8_t *dst)
{
    static float shapes[5][256];
    float norm[5];
    const uint32_t dir = 32 + WT_MAX_TABLES * 32;
    const uint32_t frame_bytes = WT_FRAME_LEN * 2;
    const uint32_t total = KEYS_BUILTIN_BYTES;
    memset(dst, 0, total);
    /* header */
    wr32(dst, WT_MAGIC0); wr32(dst + 4, WT_MAGIC1);
    wr32(dst + 8, 1); wr32(dst + 12, WT_FRAMES); wr32(dst + 16, WT_LEVELS);
    wr32(dst + 20, WT_FRAME_LEN); wr32(dst + 24, total); wr32(dst + 28, WT_FS);
    memcpy(dst + 32, "basic", 5);
    wr32(dst + 32 + 16, dir);
    /* each shape's full-series peak */
    for (int s = 0; s < 5; s++) {
        shape_frame(s, 127, shapes[s]);
        float m = 1e-9f;
        for (int i = 0; i < 256; i++) { float a = fabsf(shapes[s][i]); if (a > m) m = a; }
        norm[s] = 1.f / m;
    }
    /* the table is scaled so its loudest sample over every level is 0.9 (level 0 is the loudest
     * for these shapes, so measure there) */
    float peak = 1e-9f;
    for (int f = 0; f < WT_FRAMES; f++) {
        float x = (float)f / (float)(WT_FRAMES - 1) * 4.f;
        int si = (int)x; if (si > 3) si = 3;
        float fr = x - (float)si;
        for (int i = 0; i < 256; i++) {
            float v = shapes[si][i] * norm[si] * (1.f - fr) + shapes[si + 1][i] * norm[si + 1] * fr;
            float a = fabsf(v); if (a > peak) peak = a;
        }
    }
    float scale = 0.9f * 32767.f / peak;
    for (int L = 0; L < WT_LEVELS; L++) {
        int keep = 127 >> L; if (keep < 1) keep = 1;
        if (L > 0) for (int s = 0; s < 5; s++) shape_frame(s, keep, shapes[s]);
        for (int f = 0; f < WT_FRAMES; f++) {
            float x = (float)f / (float)(WT_FRAMES - 1) * 4.f;
            int si = (int)x; if (si > 3) si = 3;
            float fr = x - (float)si;
            uint8_t *fp = dst + dir + ((uint32_t)L * WT_FRAMES + (uint32_t)f) * frame_bytes;
            int16_t first = 0;
            for (int i = 0; i < 256; i++) {
                float v = (shapes[si][i] * norm[si] * (1.f - fr) + shapes[si + 1][i] * norm[si + 1] * fr) * scale;
                int32_t q = (int32_t)(v >= 0.f ? v + 0.5f : v - 0.5f);
                if (q > 32767) q = 32767; if (q < -32768) q = -32768;
                fp[i * 2] = (uint8_t)(q & 255); fp[i * 2 + 1] = (uint8_t)((q >> 8) & 255);
                if (i == 0) first = (int16_t)q;
            }
            fp[512] = (uint8_t)(first & 255); fp[513] = (uint8_t)((first >> 8) & 255); /* mirror sample */
        }
    }
}
