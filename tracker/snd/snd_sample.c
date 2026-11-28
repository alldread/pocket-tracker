/* snd_sample.c: the SAMPLE engine on the hardware mixer. Design in snd_sample.h. */
#include "snd_sample.h"
#include "snd_common.h"
#include "snd_hal.h"

const char *sample_param_names[SMP_PARAMS] = { "tune", "fine", "level", "pan", "choke", "loop", "gate", "decay" };
static const float sample_defaults[SMP_PARAMS] = { 0.5f, 0.5f, 0.8f, 0.5f, 0.5f, 0.5f, 0.f, 0.5f };

float sample_default(int param) { return (param >= 0 && param < SMP_PARAMS) ? sample_defaults[param] : 0.5f; }

void sample_init(sample_t *s)
{
    memset(s, 0, sizeof *s);
    s->rate_mul = 1.f;
    for (int i = 0; i < SMP_VOICES; i++) s->v[i].hw = -1;
}

int sample_load_kit(sample_t *s, const void *data, int len)
{
    const uint8_t *d = (const uint8_t *)data;
    int count = pt_kit_parse_header(d, len, s->name);
    if (count < 0) return -1;
    sample_all_off(s);
    s->count = 0;
    s->pool_bytes = 0;
    /* one pool allocation for the whole kit, 4-aligned per sample */
    int total = 0;
    for (int i = 0; i < count; i++) {
        pt_kit_entry_t e;
        if (pt_kit_entry(d, len, i, &e) < 0) return -1;
        total += (int)((e.samples * 2u + 3u) & ~3u);
    }
    void *pool = 0;
    int in_pool = total > 0 && pt_hal_mix_alloc(total, &pool) == 0 && pool;
    uint8_t *w = (uint8_t *)pool;
    for (int i = 0; i < count; i++) {
        smp_inst_t *si = &s->inst[i];
        pt_kit_entry(d, len, i, &si->e);
        const int16_t *src = (const int16_t *)(const void *)(d + si->e.offset);
        if (in_pool) {
            memcpy(w, src, si->e.samples * 2u);
            si->pcm = (const int16_t *)(void *)w;
            w += (si->e.samples * 2u + 3u) & ~3u;
        } else {
            si->pcm = src;
        }
        /* a loop flag without points means the whole file */
        if ((si->e.flags & PT_KIT_FLAG_LOOP) && si->e.loop_end <= si->e.loop_start) {
            si->e.loop_start = 0; si->e.loop_end = (int32_t)si->e.samples;
        }
    }
    s->count = count;
    s->pool_bytes = in_pool ? total : 0;
    return count;
}

int sample_active(const sample_t *s)
{
    int n = 0;
    for (int i = 0; i < SMP_VOICES; i++) n += s->v[i].active;
    return n;
}

static void voice_stop(sample_t *s, smp_voice_t *v)
{
    if (v->hw >= 0) pt_hal_mix_stop(v->hw);
    v->hw = -1; v->active = 0; v->releasing = 0;
    (void)s;
}

/* hardware voices are added after pt_snd's OUT_TRIM: the same -4 dB keeps the samples in balance
 * with the CPU parts and leaves the sum room below full scale */
#define SMP_TRIM 0.63f

static void voice_apply(const sample_t *s, smp_voice_t *v)
{
    if (v->hw < 0) return;
    float g = s->muted ? 0.f : v->vol * SMP_TRIM;
    float pl = sqrtf(1.f - v->pan), pr = sqrtf(v->pan);
    int vl = (int)(g * pl * 255.f + 0.5f), vr = (int)(g * pr * 255.f + 0.5f);
    int rate = (int)((float)v->rate_hz * s->rate_mul);
    if (rate < 100) rate = 100;
    pt_hal_mix_set(v->hw, rate, iclamp(vl, 0, 255), iclamp(vr, 0, 255));
}

static smp_voice_t *alloc_voice(sample_t *s)
{
    smp_voice_t *best = 0; uint32_t oldest = 0xFFFFFFFFu;
    for (int i = 0; i < SMP_VOICES; i++) {
        smp_voice_t *v = &s->v[i];
        if (!v->active) return v;
        if (v->hw >= 0 && !pt_hal_mix_active(v->hw)) { v->active = 0; v->hw = -1; return v; }
        uint32_t a = v->age + (v->releasing ? 0u : 0x40000000u);
        if (a < oldest) { oldest = a; best = v; }
    }
    if (best) voice_stop(s, best);
    return best;
}

int sample_note_on(sample_t *s, int inst, int note, int vel, int track, const float *knobs, float bend)
{
    if (inst < 0 || inst >= s->count) return -1;
    smp_inst_t *si = &s->inst[inst];
    if (si->e.samples == 0) return -1;
    float kb[SMP_PARAMS];
    for (int i = 0; i < SMP_PARAMS; i++) kb[i] = knobs ? clampf(knobs[i], 0.f, 1.f) : sample_defaults[i];

    /* choke group */
    int choke = si->e.choke;
    if (kb[SK_CHOKE] < 0.45f || kb[SK_CHOKE] > 0.55f) choke = (int)(kb[SK_CHOKE] * 8.f + 0.5f);
    if (choke > 0)
        for (int i = 0; i < SMP_VOICES; i++)
            if (s->v[i].active && s->v[i].choke == choke) voice_stop(s, &s->v[i]);
    /* one voice per track: a new note on the same track replaces the old one (gated or looped) */
    for (int i = 0; i < SMP_VOICES; i++)
        if (s->v[i].active && s->v[i].track == track && (s->v[i].gated)) voice_stop(s, &s->v[i]);

    smp_voice_t *v = alloc_voice(s);
    if (!v) return -1;
    float semis = (float)(note - si->e.root) + (kb[SK_TUNE] - 0.5f) * 24.f + (kb[SK_FINE] - 0.5f) * 2.f + bend;
    float rate = (float)si->e.rate * powf(2.f, semis / 12.f);
    int loop = (si->e.flags & PT_KIT_FLAG_LOOP) != 0;
    if (kb[SK_LOOP] < 0.25f) loop = 0;
    if (kb[SK_LOOP] > 0.75f) loop = 1;
    int ls = 0, le = 0;
    if (loop) {
        ls = si->e.loop_start; le = si->e.loop_end;
        if (le <= ls) { ls = 0; le = (int)si->e.samples; }
        if (le > (int)si->e.samples) le = (int)si->e.samples;
    }
    v->vol = clampf((float)vel / 127.f, 0.f, 1.f) * kb[SK_LEVEL];
    v->pan = kb[SK_PAN];
    v->rate_hz = (int)clampf(rate, 100.f, 4000000.f);
    v->inst = inst; v->track = track; v->choke = choke;
    v->gated = loop || kb[SK_GATE] >= 0.5f || (si->e.flags & PT_KIT_FLAG_GATE);
    v->releasing = 0;
    v->age = s->age_counter++;
    if (kb[SK_DECAY] < 0.49f) {
        /* -60 dB after t seconds, t = 1.5 s at 0.25 .. 50 ms at 0, applied once per tick */
        float t = 0.05f + (kb[SK_DECAY] / 0.49f) * (kb[SK_DECAY] / 0.49f) * 2.95f;
        v->decay_mul = expf(-6.907755f / (t * 60.f));
    } else v->decay_mul = 1.f;
    float g = s->muted ? 0.f : v->vol * SMP_TRIM;
    int rate_i = (int)((float)v->rate_hz * s->rate_mul);
    v->hw = pt_hal_mix_play(si->pcm, (int)si->e.samples, rate_i < 100 ? 100 : rate_i,
                            iclamp((int)(g * 255.f + 0.5f), 0, 255), iclamp((int)(v->pan * 255.f + 0.5f), 0, 255), ls, le);
    if (v->hw < 0) { v->active = 0; return -1; }
    v->active = 1;
    voice_apply(s, v);   /* the play call's pan law differs from the tick's: set the exact gains now */
    return v->hw;
}

void sample_note_off(sample_t *s, int track)
{
    for (int i = 0; i < SMP_VOICES; i++) {
        smp_voice_t *v = &s->v[i];
        if (v->active && v->track == track && v->gated && !v->releasing) v->releasing = 1;
    }
}

void sample_all_off(sample_t *s)
{
    for (int i = 0; i < SMP_VOICES; i++) if (s->v[i].active) voice_stop(s, &s->v[i]);
}

void sample_bend(sample_t *s, int track, float semis)
{
    for (int i = 0; i < SMP_VOICES; i++) {
        smp_voice_t *v = &s->v[i];
        if (!v->active || v->track != track) continue;
        /* relative to what is playing now (the tracker sends the offset it wants from here) */
        v->rate_hz = (int)clampf((float)v->rate_hz * powf(2.f, semis / 12.f), 100.f, 4000000.f);
        voice_apply(s, v);
    }
}

void sample_set_volume(sample_t *s, int track, float vol01)
{
    for (int i = 0; i < SMP_VOICES; i++)
        if (s->v[i].active && s->v[i].track == track) { s->v[i].vol = clampf(vol01, 0.f, 1.f); voice_apply(s, &s->v[i]); }
}

void sample_scale_volume(sample_t *s, int track, float k)
{
    for (int i = 0; i < SMP_VOICES; i++)
        if (s->v[i].active && s->v[i].track == track) { s->v[i].vol = clampf(s->v[i].vol * k, 0.f, 1.f); voice_apply(s, &s->v[i]); }
}

void sample_set_pan(sample_t *s, int track, float pan01)
{
    for (int i = 0; i < SMP_VOICES; i++)
        if (s->v[i].active && s->v[i].track == track) { s->v[i].pan = clampf(pan01, 0.f, 1.f); voice_apply(s, &s->v[i]); }
}

void sample_mute(sample_t *s, int on)
{
    if (s->muted == (on != 0)) return;
    s->muted = on != 0;
    for (int i = 0; i < SMP_VOICES; i++) if (s->v[i].active) voice_apply(s, &s->v[i]);
}

void sample_tick(sample_t *s, float rate_mul)
{
    int rate_changed = rate_mul != s->rate_mul;
    s->rate_mul = rate_mul;
    for (int i = 0; i < SMP_VOICES; i++) {
        smp_voice_t *v = &s->v[i];
        if (!v->active) continue;
        if (v->hw < 0 || !pt_hal_mix_active(v->hw)) { v->active = 0; v->hw = -1; continue; }
        int changed = rate_changed;
        if (v->releasing) { v->vol *= 0.55f; changed = 1; }          /* about 70 ms to -60 dB */
        if (v->decay_mul < 1.f) { v->vol *= v->decay_mul; changed = 1; }
        if (v->vol < 0.002f) { voice_stop(s, v); continue; }
        if (changed) voice_apply(s, v);
    }
}
