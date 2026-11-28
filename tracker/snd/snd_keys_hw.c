/* snd_keys_hw.c: KEYS on the hardware mixer. Design in snd_keys_hw.h. */
#include "snd_keys_hw.h"
#include "snd_common.h"
#include "snd_hal.h"
#include "snd_keys.h"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int16_t *wave_at(const keyshw_t *k, int table, int morph, int lvl)
{
    return k->bank + (((table * KHW_MORPHS) + morph) * k->levels + lvl) * KHW_WAVE;
}

int keyshw_init(keyshw_t *k, const wt_engine_t *wt)
{
    memset(k, 0, sizeof *k);
    k->rate_mul = 1.f;
    k->duck = 1.f;
    for (int i = 0; i < KHW_VOICES; i++) k->v[i].hw = -1;
    if (!wt || !wt->valid) return 0;
    k->blk = wt->blk;
    k->n_tables = (int)wt->n_tables > KHW_MAX_TABLES ? KHW_MAX_TABLES : (int)wt->n_tables;
    k->levels = (int)wt->levels;
    k->frames = (int)wt->frames;
    k->bank_bytes = k->n_tables * KHW_MORPHS * k->levels * KHW_WAVE * 2;
    void *mem = 0;
    if (pt_hal_mix_alloc(k->bank_bytes, &mem) != 0 || !mem) return 0;
    k->bank = (int16_t *)mem;
    for (int t = 0; t < k->n_tables; t++) {
        const uint8_t *tbase = k->blk + rd32(k->blk + 32 + (uint32_t)t * 32 + 16);
        for (int m = 0; m < KHW_MORPHS; m++) {
            int32_t green = m * 32767 / (KHW_MORPHS - 1);
            uint32_t pos = (uint32_t)green * (uint32_t)(k->frames - 1);
            uint32_t fa = pos >> 15, fb = fa + 1;
            int32_t wb = (int32_t)(pos & 0x7FFF), wa = 32767 - wb;
            if (fb >= (uint32_t)k->frames) fb = fa;
            for (int L = 0; L < k->levels; L++) {
                const uint8_t *lbase = tbase + (uint32_t)L * (uint32_t)k->frames * WT_FRAME_LEN * 2;
                const int16_t *a = (const int16_t *)(const void *)(lbase + fa * WT_FRAME_LEN * 2);
                const int16_t *b = (const int16_t *)(const void *)(lbase + fb * WT_FRAME_LEN * 2);
                int16_t *dst = wave_at(k, t, m, L);
                for (int i = 0; i < KHW_WAVE; i++)
                    dst[i] = (int16_t)(mulq15(a[i], (int16_t)wa) + mulq15(b[i], (int16_t)wb));
            }
        }
    }
    k->ok = 1;
    return 1;
}

int keyshw_active(const keyshw_t *k)
{
    int n = 0;
    for (int i = 0; i < KHW_VOICES; i++) n += k->v[i].active;
    return n;
}

static void voice_stop(khw_voice_t *v)
{
    if (v->hw >= 0) pt_hal_mix_stop(v->hw);
    v->hw = -1; v->active = 0; v->stage = 0;
}

static int rate_for(float midi)
{
    float hz = midi2hz(midi);
    if (hz > 12000.f) hz = 12000.f;
    return (int)(hz * (float)KHW_WAVE);
}

static int level_for(const keyshw_t *k, float midi)
{
    float cyc = midi2hz(midi) / SR_F;
    if (cyc > 0.49f) cyc = 0.49f;
    uint32_t inc = (uint32_t)(cyc * 4294967296.f);
    int L = k->levels - 1;
    while (L > 0 && inc < wt_level_inc[L]) L--;
    return L;
}

/* The hardware voices play straight into the Pocket's mixer, past the master level and the
 * limiter, and a full scale single cycle wave at volume 255 came out about 12 dB louder than the
 * CPU keys at the same knob settings. This trim matches the two engines. */
#define KHW_TRIM 0.16f   /* 0.25 matched the CPU keys; x0.63 follows pt_snd's OUT_TRIM */

static void voice_apply(const keyshw_t *k, khw_voice_t *v)
{
    if (v->hw < 0) return;
    float g = k->muted ? 0.f : v->vel * v->level * v->gain * v->env * k->duck * KHW_TRIM;
    float pl = sqrtf(1.f - v->pan), pr = sqrtf(v->pan);
    int rate = (int)((float)v->rate_hz * k->rate_mul);
    if (rate < 100) rate = 100;
    pt_hal_mix_set(v->hw, rate, iclamp((int)(g * pl * 255.f + 0.5f), 0, 255), iclamp((int)(g * pr * 255.f + 0.5f), 0, 255));
}

int keyshw_note_on(keyshw_t *k, int id, float midi, int vel, const float *knobs)
{
    if (!k->ok) return -1;
    khw_voice_t *best = 0; uint32_t oldest = 0xFFFFFFFFu;
    for (int i = 0; i < KHW_VOICES; i++) {
        khw_voice_t *v = &k->v[i];
        if (!v->active) { best = v; break; }
        if (v->hw >= 0 && !pt_hal_mix_active(v->hw)) { v->active = 0; v->hw = -1; best = v; break; }
        uint32_t a = v->age + (v->stage == 4 ? 0u : 0x40000000u);
        if (a < oldest) { oldest = a; best = v; }
    }
    if (!best) return -1;
    if (best->active) voice_stop(best);
    khw_voice_t *v = best;
    float table = knobs ? clampf(knobs[KK_TABLE], 0.f, 0.9999f) : 0.f;
    float morph = knobs ? clampf(knobs[KK_MORPH], 0.f, 1.f) : 0.f;
    float e = knobs ? clampf(knobs[KK_ENV], 0.f, 1.f) : 0.35f;
    v->level = knobs ? clampf(knobs[KK_LEVEL], 0.f, 1.f) : 0.9f;
    v->table = (int)(table * (float)k->n_tables);
    v->morph = (int)(morph * (float)(KHW_MORPHS - 1) + 0.5f);
    v->midi = midi; v->bend = 0.f;
    v->vel = clampf((float)vel / 127.f, 0.f, 1.f);
    v->gain = 1.f; v->pan = 0.5f;
    v->id = id;
    v->lvl = level_for(k, midi);
    v->rate_hz = rate_for(midi);
    /* the ADSR at 60 Hz: e = 0 plucky (1 ms, 200 ms, 0.25, 80 ms) .. 1 pad (600 ms, 1 s, 1.0, 1.9 s) */
    float a_ms = 1.f + e * e * 600.f, d_ms = 200.f + e * 800.f, r_ms = 80.f + e * e * 1800.f;
    v->a_step = 16.667f / a_ms; if (v->a_step > 1.f) v->a_step = 1.f;
    v->d_c = 1.f - expf(-16.667f / d_ms);
    v->r_c = 1.f - expf(-16.667f / r_ms);
    v->s_lvl = 0.25f + 0.75f * e;
    v->stage = 1;
    v->env = v->a_step >= 1.f ? 1.f : v->a_step;   /* the first step happens now, not a tick later */
    if (v->env >= 1.f) { v->env = 1.f; v->stage = 2; }
    v->age = k->age_counter++;
    float g = k->muted ? 0.f : v->vel * v->level * v->env * k->duck * KHW_TRIM;
    v->hw = pt_hal_mix_play(wave_at(k, v->table, v->morph, v->lvl), KHW_WAVE, v->rate_hz,
                            iclamp((int)(g * 255.f + 0.5f), 0, 255), 128, 0, KHW_WAVE);
    if (v->hw < 0) { v->active = 0; return -1; }
    v->active = 1;
    voice_apply(k, v);   /* the same gain law the ticks use, so the first tick is not a step */
    return v->hw;
}

void keyshw_note_off(keyshw_t *k, int id)
{
    for (int i = 0; i < KHW_VOICES; i++)
        if (k->v[i].active && k->v[i].id == id && k->v[i].stage != 4) k->v[i].stage = 4;
}

void keyshw_all_off(keyshw_t *k)
{
    for (int i = 0; i < KHW_VOICES; i++) if (k->v[i].active) voice_stop(&k->v[i]);
}

void keyshw_bend(keyshw_t *k, int id, float semis)
{
    for (int i = 0; i < KHW_VOICES; i++) {
        khw_voice_t *v = &k->v[i];
        if (v->active && v->id == id && v->bend != semis) {
            v->bend = semis;
            v->rate_hz = rate_for(v->midi + semis);
            voice_apply(k, v);
        }
    }
}

void keyshw_set_volume(keyshw_t *k, int id, float vol01)
{
    for (int i = 0; i < KHW_VOICES; i++)
        if (k->v[i].active && k->v[i].id == id) { k->v[i].gain = clampf(vol01, 0.f, 1.f); voice_apply(k, &k->v[i]); }
}

void keyshw_set_pan(keyshw_t *k, int id, float pan01)
{
    for (int i = 0; i < KHW_VOICES; i++)
        if (k->v[i].active && k->v[i].id == id) { k->v[i].pan = clampf(pan01, 0.f, 1.f); voice_apply(k, &k->v[i]); }
}

void keyshw_mute(keyshw_t *k, int on)
{
    if (k->muted == (on != 0)) return;
    k->muted = on != 0;
    for (int i = 0; i < KHW_VOICES; i++) if (k->v[i].active) voice_apply(k, &k->v[i]);
}

void keyshw_set_duck(keyshw_t *k, float gain01)
{
    gain01 = clampf(gain01, 0.f, 1.f);
    if (fabsf(gain01 - k->duck) < 1.f / 64.f && !(gain01 >= 1.f && k->duck < 1.f)) return;   /* each write is an OS call per voice: 1/64 keeps them to a few per dip */
    k->duck = gain01;
    for (int i = 0; i < KHW_VOICES; i++) if (k->v[i].active) voice_apply(k, &k->v[i]);
}

void keyshw_tick(keyshw_t *k, float rate_mul)
{
    int rate_changed = rate_mul != k->rate_mul;
    k->rate_mul = rate_mul;
    for (int i = 0; i < KHW_VOICES; i++) {
        khw_voice_t *v = &k->v[i];
        if (!v->active) continue;
        if (v->hw < 0 || !pt_hal_mix_active(v->hw)) { v->active = 0; v->hw = -1; continue; }
        int changed = rate_changed;
        switch (v->stage) {
        case 1: v->env += v->a_step; if (v->env >= 1.f) { v->env = 1.f; v->stage = 2; } changed = 1; break;
        case 2: v->env += v->d_c * (v->s_lvl - v->env); if (v->env - v->s_lvl < 0.002f) { v->env = v->s_lvl; v->stage = 3; } changed = 1; break;
        case 3: break;
        case 4: v->env += v->r_c * (0.f - v->env); changed = 1;
            if (v->env < 0.004f) { voice_stop(v); continue; }
            break;
        default: break;
        }
        if (changed) voice_apply(k, v);
    }
}
