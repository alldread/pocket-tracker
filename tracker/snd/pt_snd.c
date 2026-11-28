/*
 * pt_snd.c: the glue. Owns every engine, routes the tracker's calls, mixes the buses, runs the
 * plate and the chorus, the throws and the limiter, and converts to int16.
 *
 * Signal flow per block (n <= 64 frames):
 *   drums (CPU) ---------------------------+--> L/R
 *   bass  (CPU) --- pan ------------------>+        \
 *   keys  (CPU) --- pan ------------------>+         +--> throws (stutter, filter, tape) --> limiter --> int16
 *   bass + keys * chorus knobs --> Juno chorus (stereo, wet) --> L/R
 *   drums + bass + keys * send knobs + master * wash --> plate (mono in, stereo wet) --> L/R
 *   samples and hardware keys play on the hardware mixer: no CPU, summed by the hardware after us.
 *   the SYNTH kind plays on the FPGA voice engine (snd_synth_hw.c), also summed after us; on a
 *   bitstream without it (HW_FEATURES bit 31 clear) the kind is silent.
 */
#include "pt_snd.h"
#include "snd_common.h"
#include "snd_hal.h"
#include "snd_drums.h"
#include "snd_bass.h"
#include "snd_keys.h"
#include "snd_keys_hw.h"
#include "snd_sample.h"
#include "snd_fx.h"
#include "plate.h"
#include "chorus.h"

#define TICK_FRAMES (SR / 60)

/* the master knob ids, labels and shipped bytes are the shared table in trk/track_kinds.h
 * (PT_MK_*, pt_master_default_byte); the short names here are for the tests and logs */
enum { MK_VERB_SIZE = PT_MK_VERB_SIZE, MK_VERB_TONE = PT_MK_VERB_TONE, MK_VERB_PRE = PT_MK_VERB_PRE, MK_VERB_LEVEL = PT_MK_VERB_LEVEL,
       MK_CHORUS_MODE = PT_MK_CHORUS_MODE, MK_CHORUS_DEPTH = PT_MK_CHORUS_DEPTH, MK_CHORUS_TONE = PT_MK_CHORUS_TONE,
       MK_LEVEL = PT_MK_LEVEL, MK_STUTTER = PT_MK_STUTTER, MK_DUCK = PT_MK_DUCK, MK_DUCK_REL = PT_MK_DUCK_REL,
       MK_DUCK_SYN = PT_MK_DUCK_SYN, MK_GLUE = PT_MK_GLUE, MK_TILT = PT_MK_TILT, MK_AIR = PT_MK_AIR, MK_WIDE = PT_MK_WIDE,
       MK_SPREAD = PT_MK_SPREAD, MK_DRIVE = PT_MK_DRIVE, MK_COUNT = PT_MK_COUNT };
static const char *master_names[MK_COUNT] = {
    "verb size", "verb tone", "verb pre", "verb level", "chorus mode", "chorus depth", "chorus tone", "level", "stutter",
    "duck", "duck rel", "duck syn", "glue", "tilt", "air", "wide", "spread", "drive"
};
/* unity level is 0xCC (0.8): it sat at 1.0 (+1.9 dB) while the kick was at 0.3; with the kick back at
 * 0.6 (2026-10-21) unity keeps the demo off the limiter */
static float master_default(int i) { return (float)pt_master_default_byte(i) / 255.f; }

typedef struct { int kind, inst, note, vel, active, hw; float bend; } track_t;   /* hw: the voice is on the hardware mixer or the FPGA */

/* The hardware event queue. The Pocket keeps about 85 ms of our stream queued ahead of the ear
 * (PT_AUDIO_TARGET_PAIRS), but the FPGA synth, the hardware keys and the samples join the stream
 * where it LEAVES that queue, so a note sent the moment the sequencer fires lands 85 ms before the
 * drums it belongs with (the lead sounded early and off the grid, 2026-10-21). Events for those
 * voices wait here until their stream sample is about to be heard: due = the event's stream
 * position minus the voice's own lag (the synth engine runs 255 samples ahead in its FIFO), and it
 * runs once the playhead (frames rendered minus frames still queued) is within HW_MARGIN of due.
 * On the host nothing waits (pt_hal_audio_queued is 0 unless PT_AHEAD models the Pocket). */
#define HWQ_LEN 64
#define HW_MARGIN 192           /* 4 ms: the pump runs about every 8 ms, so this centres the error */
enum { HQ_ON, HQ_OFF, HQ_PARAM };
typedef struct { uint8_t type, kind, track; int inst, note, vel, param, value; uint32_t due; } hw_ev_t;

static struct {
    int inited;
    drums_t drums;
    bass_t bass;
    keys_t keys;
    keyshw_t khw;
    sample_t smp;
    fx_t fx;
    plate_t plate;
    chorus_t chorus;
    float params[PT_KIND_COUNT][PT_SND_MAX_INST][PT_SND_PARAMS];
    int bass_inst, keys_inst;      /* which parameter set the mono engines hold */
    float bass_pan, keys_pan;      /* 0..1 from PT_PARAM_PAN */
    float bass_vol;                /* 0..1 from PT_PARAM_VOLUME */
    float synth_pan[PT_SND_TRACKS];   /* 0..1 per track: the driver resets pan at each note on */
    int synth_hw;                  /* the FPGA voice engine answered at init */
    track_t track[PT_SND_TRACKS];
    /* the MIXER: per track fader gain (PT_PARAM_TRACK_VOL, E0 = 1.0), the last PT_PARAM_VOLUME the
     * hardware voices took (their volume is fader x that), and the meter levels */
    float tgain[PT_SND_TRACKS], tvol[PT_SND_TRACKS];
    float tlev[PT_SND_TRACKS], hwlev[PT_SND_TRACKS];
    int pad_track[N_PADS];         /* the track that last hit each drum pad */
    int bass_track, keys_track;    /* the track the mono bass and the CPU keys bus belong to */
    int mute[PT_KIND_COUNT];
    float master[MK_COUNT];
    int tick_frames;
    pt_snd_cycles_t cyc;
    int wt_from_file, kit_loaded;
    float peak_l, peak_r;
    uint32_t nan_count;
    float lim_min, comp_min;
    uint32_t pos;                  /* frames rendered so far (the stream position) */
    /* The kick keyed ducker (DUCK, DUCK REL, DUCK SYN). duck_env is a follower set to 1 by every
     * kick (its own, so the kick's DECAY knob never changes the pump) and released per block by
     * fast_exp2f(duck_k * n); the bass and the CPU keys take 1 - depth * env, ramped across the
     * block from duck_g (the last block's gain). The chip voices (the FPGA synth, the hardware keys)
     * are heard 85 ms after this stream, so their dip is evaluated against the same playhead the
     * note queue uses, from the ring of the last kicks' stream positions (duck_chip). */
    float duck_env, duck_g, duck_k, duck_depth, duck_syn;
    uint32_t kick_pos[8];
    uint32_t kick_n;
    hw_ev_t hq[HWQ_LEN];
    int hq_head, hq_n;
    int hq_pending[PT_SND_TRACKS]; /* queued events per track, so later events keep their order */
    uint8_t hq_kind[PT_SND_TRACKS];
} S;

#define OUT_TRIM 0.71f   /* -3 dB (was -4: the chip voices sit 20 dB down now, so less room is needed; 2026-10-21 mix pass) */

static int16_t plate_lines[PLATE_LINES_SAMPLES];
/* the drum pads' memory: each hit's samples, kept for the next hit of the same sound (2 MB) */
static float drum_mem[DRUM_MEM_SAMPLES];
/* the plate's half-rate input and output batches (see render_block) */
static struct {
    int16_t in[PLATE_BLOCK], out[PLATE_BLOCK], outr[PLATE_BLOCK];
    int n, pos, phase, fed;
    int16_t prev, prevr;
    float x1, x2;
} PL;
static int16_t chorus_ring[CHORUS_RING_SAMPLES];
static uint8_t builtin_wt[KEYS_BUILTIN_BYTES];

/* ---------------------------------------------------------------- parameters */

int pt_snd_param_count(int kind)
{
    switch (kind) {
    case PT_KIND_DRUM: return DRUM_PARAMS;
    case PT_KIND_BASS: return BASS_PARAMS;
    case PT_KIND_KEYS: return KEYS_PARAMS;
    case PT_KIND_SAMPLE: return SMP_PARAMS;
    case PT_KIND_SYNTH: return pt_snd_synth_hw_param_count();
    default: return 0;
    }
}

const char *pt_snd_param_name(int kind, int i)
{
    if (i < 0 || i >= pt_snd_param_count(kind)) return "";
    switch (kind) {
    case PT_KIND_DRUM: return drum_param_names[i];
    case PT_KIND_BASS: return bass_param_names[i];
    case PT_KIND_KEYS: return keys_param_names[i];
    case PT_KIND_SAMPLE: return sample_param_names[i];
    case PT_KIND_SYNTH: return pt_snd_synth_hw_param_name(i);
    default: return "";
    }
}

static float param_default(int kind, int inst, int i)
{
    switch (kind) {
    case PT_KIND_DRUM: return drums_default(inst % N_PADS, i);
    case PT_KIND_BASS: return bass_default(i);
    case PT_KIND_KEYS: return keys_default(i);
    case PT_KIND_SAMPLE: return sample_default(i);
    case PT_KIND_SYNTH: return pt_snd_synth_hw_param_default(i);
    default: return 0.5f;
    }
}

static int valid_ki(int kind, int inst, int i)
{
    return kind >= 0 && kind < PT_KIND_COUNT && inst >= 0 && inst < PT_SND_MAX_INST && i >= 0 && i < PT_SND_PARAMS;
}

float pt_snd_param_get(int kind, int inst, int i)
{
    if (!valid_ki(kind, inst, i)) return 0.f;
    return S.params[kind][inst][i];
}

static void load_bass_inst(int inst)
{
    S.bass_inst = inst;
    for (int i = 0; i < BASS_PARAMS; i++) bass_set(&S.bass, i, S.params[PT_KIND_BASS][inst][i]);
}

static void load_keys_inst(int inst)
{
    S.keys_inst = inst;
    for (int i = 0; i < KEYS_PARAMS; i++) keys_set(&S.keys, i, S.params[PT_KIND_KEYS][inst][i]);
}

void pt_snd_param_set(int kind, int inst, int i, float v01)
{
    if (!valid_ki(kind, inst, i) || !S.inited) return;
    v01 = clampf(v01, 0.f, 1.f);
    S.params[kind][inst][i] = v01;
    switch (kind) {
    case PT_KIND_DRUM: drums_set(&S.drums, inst % N_PADS, i, v01); break;
    case PT_KIND_BASS: if (inst == S.bass_inst) bass_set(&S.bass, i, v01); break;
    case PT_KIND_KEYS: if (inst == S.keys_inst) keys_set(&S.keys, i, v01); break;
    /* the synth copies its knobs at note on; this re-sends them to the voices already sounding */
    case PT_KIND_SYNTH: pt_snd_synth_hw_set_knobs(inst, S.params[PT_KIND_SYNTH][inst]); break;
    default: break;   /* samples read their knobs at note on */
    }
}

const char *pt_snd_inst_name(int kind, int inst)
{
    if (kind == PT_KIND_DRUM && inst >= 0) return drum_names[inst % N_PADS];
    if (kind == PT_KIND_SAMPLE && inst >= 0 && inst < S.smp.count) return S.smp.inst[inst].e.name;
    return "";
}

int pt_snd_master_count(void) { return MK_COUNT; }
const char *pt_snd_master_name(int i) { return (i >= 0 && i < MK_COUNT) ? master_names[i] : ""; }
float pt_snd_master_get(int i) { return (i >= 0 && i < MK_COUNT) ? S.master[i] : 0.f; }

/* The ducker's knob laws (run when a knob moves, so the libm calls are fine here):
 *   DUCK      depth, linear: the dip is 1 - depth at the kick, so 0x80 (0.5) is -6 dB, 0xFF silence
 *   DUCK REL  release time 30 ms .. 600 ms, 30 x 20^(v^0.68) ms: 150 ms at the shipped 0x66
 *   DUCK SYN  how much of that depth the chip voices take (0xFF = the same dip as the bass) */
static void duck_set_knobs(void)
{
    float v = S.master[MK_DUCK_REL];
    float rel_ms = 30.f * powf(20.f, powf(v, 0.68f));
    S.duck_depth = S.master[MK_DUCK];
    S.duck_syn = S.master[MK_DUCK_SYN];
    S.duck_k = -1.44269504f / (rel_ms * 0.001f * SR_F);   /* log2 of the per frame decay */
    /* DUCK to 0 in a dip: only the follower is dropped; duck_g is left for duck_block to ramp back
     * to 1 over the next block, so the bass bus never takes a one sample step */
    if (S.duck_depth <= 0.f) S.duck_env = 0.f;
}

void pt_snd_master_set(int i, float v01)
{
    if (i < 0 || i >= MK_COUNT || !S.inited) return;
    S.master[i] = clampf(v01, 0.f, 1.f);
    switch (i) {
    case MK_STUTTER: {
        int div = S.master[i] < 0.25f ? 4 : S.master[i] < 0.5f ? 8 : S.master[i] < 0.75f ? 16 : 32;
        fx_set_stutter_div(&S.fx, div);
        break; }
    case MK_DUCK: case MK_DUCK_REL: case MK_DUCK_SYN:
        duck_set_knobs();
        if (S.duck_depth * S.duck_syn <= 0.f) { pt_snd_synth_hw_set_duck(1.f); keyshw_set_duck(&S.khw, 1.f); }
        break;
    case MK_GLUE: fx_set_glue(&S.fx, S.master[i]); break;
    case MK_WIDE: pt_snd_synth_hw_set_wide(S.master[i]); break;
    case MK_SPREAD: fx_set_spread(&S.fx, S.master[i]); break;
    case MK_DRIVE: fx_set_drive(&S.fx, S.master[i]); break;
    case MK_TILT: case MK_AIR: fx_set_tone(&S.fx, S.master[MK_TILT], S.master[MK_AIR]); break;
    default: break;
    }
}

void pt_snd_set_tempo(float bpm) { if (S.inited) fx_set_tempo(&S.fx, bpm); }
int pt_snd_fx_active(int id) { return fx_active(&S.fx, id); }

/* ---------------------------------------------------------------- data */

int pt_snd_load_kit(const void *data, int len)
{
    if (!S.inited) return -1;
    int n = sample_load_kit(&S.smp, data, len);
    S.kit_loaded = n > 0;
    return n;
}

int pt_snd_load_wavetables(const void *data, int len)
{
    if (!S.inited || len < 32) return 0;
    if (!keys_attach(&S.keys, data)) return 0;
    S.wt_from_file = 1;
    /* Keep the hardware keys' bank from init when there is one: the mixer pool has no free, and a
     * second bank for six tables did not fit beside the first on the Pocket, so the keys fell back
     * to the CPU engine (21% of the CPU, measured). The CPU keys use the file's tables either way. */
    if (!S.khw.ok) { keyshw_all_off(&S.khw); keyshw_init(&S.khw, &S.keys.wt); }
    return 1;
}

int pt_snd_kit_count(void) { return S.smp.count; }
const char *pt_snd_kit_name(void) { return S.smp.name; }
int pt_snd_wavetable_count(void) { return S.keys.wt.valid ? (int)S.keys.wt.n_tables : 0; }
const char *pt_snd_wavetable_name(int i)
{
    if (!S.keys.wt.valid || i < 0 || i >= (int)S.keys.wt.n_tables) return "";
    return (const char *)(S.keys.wt.blk + 32 + i * 32);
}
int pt_snd_keys_hw_ready(void) { return S.khw.ok; }

/* ---------------------------------------------------------------- init */

void pt_snd_init(void)
{
    if (S.inited) return;
    memset(&S, 0, sizeof S);
    S.inited = 1;
    drums_init(&S.drums, drum_mem);
    bass_init(&S.bass);
    keys_init(&S.keys, 0, builtin_wt);
    sample_init(&S.smp);
    fx_init(&S.fx);
    plate_init(&S.plate, plate_lines);
    memset(&PL, 0, sizeof PL);
    chorus_init(&S.chorus, chorus_ring);
    for (int k = 0; k < PT_KIND_COUNT; k++)
        for (int inst = 0; inst < PT_SND_MAX_INST; inst++)
            for (int i = 0; i < PT_SND_PARAMS; i++)
                S.params[k][inst][i] = param_default(k, inst, i);
    for (int i = 0; i < MK_COUNT; i++) S.master[i] = master_default(i);
    S.bass_pan = S.keys_pan = 0.5f;
    S.bass_vol = 1.f;
    for (int t = 0; t < PT_SND_TRACKS; t++) { S.synth_pan[t] = 0.5f; S.tgain[t] = 1.f; S.tvol[t] = 1.f; }
    S.bass_inst = S.keys_inst = 0;
    S.lim_min = S.comp_min = 1.f;
    S.duck_g = 1.f;
    duck_set_knobs();
    fx_set_glue(&S.fx, S.master[MK_GLUE]);
    fx_set_tone(&S.fx, S.master[MK_TILT], S.master[MK_AIR]);
    load_bass_inst(0);
    load_keys_inst(0);
    fx_set_tempo(&S.fx, 120.f);
    /* the data files, when the HAL has them */
    void *p = 0; int len = 0;
    if (pt_hal_data_file(PT_SND_DATA_WAVETABLES, &p, &len) == 0 && p && len > 32 && keys_attach(&S.keys, p))
        S.wt_from_file = 1;
    keyshw_init(&S.khw, &S.keys.wt);
    if (pt_hal_data_file(PT_SND_DATA_KIT, &p, &len) == 0 && p && len > 0)
        S.kit_loaded = sample_load_kit(&S.smp, p, len) > 0;
    /* checks HW_FEATURES bit 31 itself, so os25 (no engine) and the host just leave SYNTH silent */
    S.synth_hw = pt_snd_synth_hw_init();
    pt_snd_synth_hw_set_wide(S.master[MK_WIDE]);
    pt_hal_log("snd: init ok, wavetables %s (%d tables), kit %s (%d samples), hw keys %s, hw synth %s\n",
               S.wt_from_file ? "from file" : "built-in", pt_snd_wavetable_count(),
               S.kit_loaded ? S.smp.name : "none", S.smp.count, S.khw.ok ? "ready" : "off",
               S.synth_hw ? "ready" : "off");
}

void pt_snd_all_off(void)
{
    if (!S.inited) return;
    bass_all_off(&S.bass);
    keys_all_off(&S.keys, 0);
    keyshw_all_off(&S.khw);
    sample_all_off(&S.smp);
    pt_snd_synth_hw_all_off();
    for (int t = 0; t < PT_SND_TRACKS; t++) S.track[t].active = 0;
}

/* ---------------------------------------------------------------- notes */

static void note_off_now(int track)
{
    track_t *t = &S.track[track];
    if (!t->active) return;
    switch (t->kind) {
    case PT_KIND_BASS: bass_note_off(&S.bass, t->note); break;
    case PT_KIND_KEYS: keys_note_off(&S.keys, track); keyshw_note_off(&S.khw, track); break;
    case PT_KIND_SAMPLE: sample_note_off(&S.smp, track); break;
    case PT_KIND_SYNTH: pt_snd_synth_hw_note_off(track); break;
    default: break;
    }
    t->active = 0;
}

static unsigned s_note_count;
unsigned pt_snd_note_count(void) { return s_note_count; }
int pt_snd_is_inited(void) { return S.inited; }

static void note_on_now(int kind, int inst, int note, int vel, int track)
{
    track_t *t = &S.track[track];
    /* a track holds one note: the new one releases the old one first */
    if (t->active) note_off_now(track);
    float bend = t->bend, g = S.tgain[track];
    t->hw = 0;
    S.tvol[track] = 1.f;
    switch (kind) {
    case PT_KIND_DRUM:
        drums_hit(&S.drums, inst % N_PADS, (float)vel / 127.f * g);   /* one shots: the fader rides the hit */
        S.pad_track[inst % N_PADS] = track;
        if (inst % N_PADS == PD_KICK) {                 /* the ducker's key, muted or not: the pump is part of the groove */
            S.duck_env = 1.f;
            S.kick_pos[S.kick_n & 7u] = S.pos;
            S.kick_n++;
        }
        break;
    case PT_KIND_BASS:
        if (inst != S.bass_inst) load_bass_inst(inst);
        S.bass.bend = bend;
        S.bass_track = track;           /* the bus takes this track's fader */
        bass_note_on(&S.bass, note, (float)vel / 127.f);
        break;
    case PT_KIND_KEYS:
        if (inst != S.keys_inst) load_keys_inst(inst);
        if (S.params[PT_KIND_KEYS][inst][KK_ENGINE] >= 0.5f && S.khw.ok) {
            keyshw_note_on(&S.khw, track, (float)note, vel, S.params[PT_KIND_KEYS][inst]);
            if (bend != 0.f) keyshw_bend(&S.khw, track, bend);
            if (g != 1.f) keyshw_set_volume(&S.khw, track, g);
            t->hw = 1;
        } else {
            keys_note_on(&S.keys, track, (float)note, (float)vel / 127.f * g);
            if (bend != 0.f) keys_bend(&S.keys, track, bend);
            S.keys_track = track;
        }
        break;
    case PT_KIND_SAMPLE:
        sample_note_on(&S.smp, inst, note, iclamp((int)((float)vel * g + 0.5f), 1, 127), track, S.params[PT_KIND_SAMPLE][inst], bend);
        t->hw = 1;
        break;
    case PT_KIND_SYNTH:
        /* the FPGA voice engine; a no-op when the bitstream has none (no CPU fallback: the CPU
         * model would cost the whole audio budget) */
        pt_snd_synth_hw_note_on(inst, note, vel, track, S.params[PT_KIND_SYNTH][inst]);
        if (bend != 0.f) pt_snd_synth_hw_bend(track, bend);
        if (S.synth_pan[track] != 0.5f) pt_snd_synth_hw_set_pan(track, S.synth_pan[track]);
        if (g != 1.f) pt_snd_synth_hw_set_volume(track, g);
        t->hw = S.synth_hw;
        break;
    default:
        /* PT_KIND_MIDI_OUT (the FPGA link) is a stub for now */
        break;
    }
    if (t->hw) S.hwlev[track] = (float)vel / 127.f * g;
    t->kind = kind; t->inst = inst; t->note = note; t->vel = vel; t->active = 1;
}

static void param_now(int kind, int track, int param, int value);

/* the voices that join the stream after the queue (see hw_ev_t) */
static int hw_kind(int kind, int inst)
{
    if (kind == PT_KIND_SYNTH) return S.synth_hw;
    if (kind == PT_KIND_SAMPLE) return 1;
    if (kind == PT_KIND_KEYS) return S.params[PT_KIND_KEYS][inst][KK_ENGINE] >= 0.5f && S.khw.ok;
    return 0;
}

static uint32_t hw_lag(int kind)
{
#ifdef PT_HOST
    (void)kind;
    return 0;                   /* the host's synth stand-in has no FIFO: it mixes the sample it is asked for */
#else
    return kind == PT_KIND_SYNTH ? 255u : 0u;
#endif
}

/* Queue the event for the moment its stream sample is heard; 0 when it is due now (or the queue is
 * full), so the caller runs it at once. */
static int hw_defer(hw_ev_t ev)
{
    uint32_t queued = pt_hal_audio_queued(), lag = hw_lag(ev.kind);
    if (queued <= lag + HW_MARGIN || S.hq_n >= HWQ_LEN) return 0;
    ev.due = S.pos - lag;
    S.hq[(S.hq_head + S.hq_n) % HWQ_LEN] = ev;
    S.hq_n++;
    S.hq_pending[ev.track]++;
    S.hq_kind[ev.track] = ev.kind;
    return 1;
}

static void hw_run(const hw_ev_t *e)
{
    switch (e->type) {
    case HQ_ON: note_on_now(e->kind, e->inst, e->note, e->vel, e->track); break;
    case HQ_OFF: note_off_now(e->track); break;
    case HQ_PARAM: param_now(e->kind, e->track, e->param, e->value); break;
    default: break;
    }
}

/* at the top of every block: run what the playhead has reached */
static void hw_dispatch(void)
{
    uint32_t playhead;
    if (!S.hq_n) return;
    playhead = S.pos - pt_hal_audio_queued() + HW_MARGIN;
    while (S.hq_n) {
        hw_ev_t ev = S.hq[S.hq_head];
        if ((int32_t)(ev.due - playhead) > 0) break;     /* still ahead of the ear */
        S.hq_head = (S.hq_head + 1) % HWQ_LEN;
        S.hq_n--;
        S.hq_pending[ev.track]--;
        hw_run(&ev);
    }
}

/* a track with queued events, or a hardware voice sounding: its next event waits in line too */
static int hw_track(int track)
{
    const track_t *t = &S.track[track];
    return S.hq_pending[track] > 0 || (t->active && t->hw);
}

int pt_snd_hw_queued(void) { return S.hq_n; }

void pt_snd_note_off(int track)
{
    if (!S.inited || track < 0 || track >= PT_SND_TRACKS) return;
    if (hw_track(track)) {
        hw_ev_t ev = { HQ_OFF, S.hq_pending[track] ? S.hq_kind[track] : (uint8_t)S.track[track].kind, (uint8_t)track, 0, 0, 0, 0, 0, 0 };
        if (hw_defer(ev)) return;
    }
    note_off_now(track);
}

void pt_snd_note_on(int kind, int inst, int note, int vel, int track)
{
    s_note_count++;
    if (!S.inited) return;
    if (kind < 0 || kind >= PT_KIND_COUNT || track < 0 || track >= PT_SND_TRACKS) return;
    if (inst < 0) inst = 0;
    if (inst >= PT_SND_MAX_INST) inst = PT_SND_MAX_INST - 1;
    note = iclamp(note, 0, 127);
    vel = iclamp(vel, 1, 127);
    if (hw_kind(kind, inst)) {
        hw_ev_t ev = { HQ_ON, (uint8_t)kind, (uint8_t)track, inst, note, vel, 0, 0, 0 };
        if (hw_defer(ev)) return;
    }
    note_on_now(kind, inst, note, vel, track);
}

void pt_snd_mute(int group, int on)
{
    if (!S.inited) return;
    if (group < 0 || group >= PT_KIND_COUNT) return;
    S.mute[group] = on != 0;
    if (group == PT_KIND_SAMPLE) sample_mute(&S.smp, on);
    if (group == PT_KIND_KEYS) keyshw_mute(&S.khw, on);
    if (group == PT_KIND_SYNTH) pt_snd_synth_hw_mute(on);
}

int pt_snd_muted(int group) { return (group >= 0 && group < PT_KIND_COUNT) ? S.mute[group] : 0; }

void pt_snd_param(int kind, int inst, int param, int value)
{
    if (!S.inited) return;
    if (param >= PT_PARAM_USER0 && param <= PT_PARAM_USER15) {
        pt_snd_param_set(kind, inst, param, (float)iclamp(value, 0, 255) / 255.f);
        return;
    }
    /* performance params: inst is the track */
    int track = inst;
    if (param == PT_PARAM_MUTE) { pt_snd_mute(kind, value); return; }
    if (track < 0 || track >= PT_SND_TRACKS) return;
    if (hw_track(track)) {
        hw_ev_t ev = { HQ_PARAM, (uint8_t)kind, (uint8_t)track, 0, 0, 0, param, value, 0 };
        if (hw_defer(ev)) return;
    }
    param_now(kind, track, param, value);
}

static void param_now(int kind, int track, int param, int value)
{
    track_t *t = &S.track[track];
    switch (param) {
    case PT_PARAM_PITCH: {
        float semis = (float)value / 256.f;
        t->bend = semis;
        if (kind == PT_KIND_BASS) S.bass.bend = semis;
        if (kind == PT_KIND_KEYS) { keys_bend(&S.keys, track, semis); keyshw_bend(&S.khw, track, semis); }
        if (kind == PT_KIND_SAMPLE) sample_bend(&S.smp, track, semis);
        if (kind == PT_KIND_SYNTH) pt_snd_synth_hw_bend(track, semis);
        break; }
    case PT_PARAM_VOLUME: {
        /* relative to the velocity the note started with (the engines took that already): a plain
         * note is 1.0, VOL -10 on a 100 note is 0.9, an instrument VOLUME of 32 is half (seq.c
         * scales by VOLUME / 64, so 64 is unity). Was value / 127, which stepped down the moment
         * any offset arrived (2026-10-21) */
        float v = (float)iclamp(value, 0, 127) / (float)(t->active && t->vel > 0 ? t->vel : 127), g = S.tgain[track];
        if (v > 2.f) v = 2.f;
        if (t->hw && t->active) S.hwlev[track] = (float)t->vel / 127.f * g * v;   /* the meter follows the level too */
        S.tvol[track] = v;
        if (kind == PT_KIND_BASS) S.bass_vol = v;
        if (kind == PT_KIND_KEYS) keyshw_set_volume(&S.khw, track, v * g);
        if (kind == PT_KIND_SAMPLE) sample_set_volume(&S.smp, track, v * g);
        if (kind == PT_KIND_SYNTH) pt_snd_synth_hw_set_volume(track, v * g);
        break; }
    case PT_PARAM_TRACK_VOL: {
        /* the mixer fader: E0 = unity. Drums and the CPU keys take it on their next note (one
         * shots and a shared bus), the bass bus at once, the hardware voices straight away */
        float g = (float)iclamp(value, 0, 255) / 224.f, was = S.tgain[track];
        if (g == was) break;
        S.tgain[track] = g;
        if (!t->active) break;
        if (t->kind == PT_KIND_KEYS) keyshw_set_volume(&S.khw, track, S.tvol[track] * g);
        if (t->kind == PT_KIND_SAMPLE && was > 0.f) sample_scale_volume(&S.smp, track, g / was);
        if (t->kind == PT_KIND_SYNTH) pt_snd_synth_hw_set_volume(track, S.tvol[track] * g);
        if (t->hw && was > 0.f) S.hwlev[track] *= g / was;
        break; }
    case PT_PARAM_PAN: {
        float p = ((float)iclamp(value, -64, 63) + 64.f) / 127.f;
        if (kind == PT_KIND_BASS) S.bass_pan = p;
        if (kind == PT_KIND_KEYS) { S.keys_pan = p; keyshw_set_pan(&S.khw, track, p); }
        if (kind == PT_KIND_SAMPLE) sample_set_pan(&S.smp, track, p);
        if (kind == PT_KIND_SYNTH) { S.synth_pan[track] = p; pt_snd_synth_hw_set_pan(track, p); }
        break; }
    default: break;
    }
}

void pt_snd_fx_throw(int id, int on)
{
    if (!S.inited) return;
    fx_throw(&S.fx, id, on);
}

/* ---------------------------------------------------------------- render */

static void snd_tick(void)
{
    float rate = fx_tape_rate(&S.fx);
    /* the meters fall about 24 dB a second; the hardware voices' estimate follows the note (held:
     * a slow fade, like a decaying sound; released: gone) */
    for (int t = 0; t < PT_SND_TRACKS; t++) {
        track_t *tr = &S.track[t];
        S.tlev[t] *= 0.955f;
        if (!tr->hw) continue;
        if (!tr->active) { S.hwlev[t] = 0.f; continue; }
        S.hwlev[t] *= 0.985f;
        if (!S.mute[tr->kind] && S.hwlev[t] > S.tlev[t]) S.tlev[t] = S.hwlev[t];
    }
    sample_tick(&S.smp, rate);
    keyshw_tick(&S.khw, rate);
}

static inline uint32_t lap(uint32_t *t0)
{
    uint32_t t1 = pt_hal_us();
    uint32_t d = t1 - *t0;
    *t0 = t1;
    return d;
}

/* The plate's 24 kHz batch: run it on PL.in when something fed it or a tail is ringing, else zero. */
static void plate_batch(float size)
{
    /* keep processing until the tail is gone (plate_t reports its wet peak) */
    if (PL.fed || S.plate.peak || S.plate.snap) {
        plate_set_knobs(&S.plate, (int32_t)(size * 16447.f), (int32_t)(S.master[MK_VERB_TONE] * 16447.f),
                        (int32_t)(S.master[MK_VERB_PRE] * 16383.f), 32767);
        plate_process_stereo(&S.plate, PL.in, PL.out, PL.outr, PLATE_BLOCK);
    } else {
        memset(PL.out, 0, sizeof PL.out);
        memset(PL.outr, 0, sizeof PL.outr);
    }
    PL.n = 0; PL.pos = 0; PL.fed = 0;
}

/* One frame of the half rate plate glue (see render_block): even frames read the midpoint of two
 * plate outputs, odd frames read one output and feed the 1-2-1 average of the last three sends. */
static inline void plate_frame(float x, float size, float g, float *lo, float *ro)
{
    float wl, wr;
    if (!PL.phase) {
        wl = (float)(PL.prev + PL.out[PL.pos]) * 0.5f;
        wr = (float)(PL.prevr + PL.outr[PL.pos]) * 0.5f;
    } else {
        wl = (float)PL.out[PL.pos];
        wr = (float)PL.outr[PL.pos];
        PL.prev = PL.out[PL.pos];
        PL.prevr = PL.outr[PL.pos];
        PL.pos++;
        int16_t v = f2s16(0.25f * PL.x2 + 0.5f * PL.x1 + 0.25f * x);
        PL.fed |= v != 0;
        PL.in[PL.n++] = v;
        if (PL.n == PLATE_BLOCK) plate_batch(size);
    }
    PL.phase ^= 1;
    PL.x2 = PL.x1; PL.x1 = x;
    *lo += wl * g; *ro += wr * g;
}

/* The ducker, once per block before the bass: release the follower by n frames and return the
 * gain's start (g0) and per frame step (dg) for a linear ramp to this block's end value. 0 when
 * nothing is to be done (the gain is 1 and stays 1), so the idle cost is two compares. With the
 * depth at 0 the end value is 1, so a knob turned off mid dip ramps out over one block. */
static int duck_block(int n, float *g0, float *dg)
{
    if (S.duck_env <= 0.f && S.duck_g >= 1.f) return 0;
    float env = S.duck_env * fast_exp2f(S.duck_k * (float)n);
    if (env < 1e-3f) env = 0.f;                    /* -60 dB of the dip: done */
    float g1 = 1.f - S.duck_depth * env;
    *g0 = S.duck_g;
    *dg = (g1 - *g0) / (float)n;
    S.duck_env = env;
    S.duck_g = g1;
    return 1;
}

/* The chip voices' dip: the newest kick the ear has reached (its stream position, less the
 * synth engine's own FIFO lag, at or before the playhead), its age in frames, the same release
 * law, and DUCK SYN of the depth. One register row per sounding synth voice when the gain moved
 * by 1/256 or more (the setters' dead band); nothing when the kick is older than the release. */
static float duck_chip_gain(uint32_t playhead, uint32_t lag)
{
    uint32_t n = S.kick_n < 8u ? S.kick_n : 8u;
    for (uint32_t k = 1; k <= n; k++) {
        int32_t t = (int32_t)(playhead - (S.kick_pos[(S.kick_n - k) & 7u] - lag));
        if (t < 0) continue;                       /* not heard yet */
        float env = fast_exp2f(S.duck_k * (float)t);
        return env >= 1e-3f ? 1.f - S.duck_depth * S.duck_syn * env : 1.f;   /* the newest kick that is due decides */
    }
    return 1.f;
}

static void duck_chip(void)
{
    uint32_t playhead = S.pos - pt_hal_audio_queued() + HW_MARGIN;
    pt_snd_synth_hw_set_duck(duck_chip_gain(playhead, hw_lag(PT_KIND_SYNTH)));
    keyshw_set_duck(&S.khw, duck_chip_gain(playhead, hw_lag(PT_KIND_KEYS)));
}

/* A mono bus into L/R, the plate send and the chorus feed, with the ducker's ramp applied on the
 * way (2026-10-21: the ramp was a pass of its own that wrote the bus back, then the pan and send
 * pass read it again; the samples are the same, the multiply now happens on the way through).
 * Returns the bus peak after the ramp. The chorus feed is only touched when ch is above 0. */
static inline float bus_mix_n(const float *bus, float *l, float *r, float *send, float *chin,
                              float pl, float pr, float sn, float ch, int do_chin, float g, float dg, int n)
{
    float pk = 0.f;
    for (int i = 0; i < n; i++) {
        float v = bus[i] * g; g += dg;
        l[i] += v * pl; r[i] += v * pr; send[i] += v * sn;
        if (do_chin) chin[i] += v * ch;
        float a = fabsf(v); if (a > pk) pk = a;
    }
    return pk;
}

static float bus_mix(const float *bus, float *l, float *r, float *send, float *chin,
                     float pl, float pr, float sn, float ch, int ducking, float g0, float dg, int n)
{
    /* not ducking: a gain of exactly 1 and no step, so v is bus[i] bit for bit */
    float g = ducking ? g0 : 1.f, step = ducking ? dg : 0.f;
    if (ch > 0.f) return bus_mix_n(bus, l, r, send, chin, pl, pr, sn, ch, 1, g, step, n);
    return bus_mix_n(bus, l, r, send, chin, pl, pr, sn, ch, 0, g, step, n);
}

static void render_block(int16_t *lr, int n)
{
    float l[BLOCK], r[BLOCK], send[BLOCK], bus[BLOCK], chin[BLOCK];
    int16_t q[BLOCK], qa[BLOCK], qb[BLOCK];
    int chorus_live = 0, ducking;
    float dk_g0 = 1.f, dk_dg = 0.f;
    /* the parts are timed on one block in eight and counted eight times: each clock read is a
     * kernel call on the Pocket, and seven a block cost more than the fx section's own work */
    const int prof = !(S.cyc.blocks & 7u);
    uint32_t t0 = prof ? pt_hal_us() : 0u, tstart = t0;
#define LAP(part) do { if (prof) S.cyc.us[part] += 8u * lap(&t0); } while (0)
    const size_t fb = sizeof(float) * (size_t)n;
    hw_dispatch();
    if (S.duck_depth * S.duck_syn > 0.f && S.kick_n && !(S.cyc.blocks & 3u)) duck_chip();   /* every 4th block: the pump only lands them every 8 ms anyway */
    ducking = duck_block(n, &dk_g0, &dk_dg);
    memset(l, 0, fb); memset(r, 0, fb); memset(send, 0, fb); memset(chin, 0, fb);

    /* drums: first in, so they add straight into the zeroed buses (the same sums as a scratch copy
     * added afterwards, without three clears and three passes); muted, they keep running into bus
     * and a scratch send so their state and meters stay live */
    if (!S.mute[PT_KIND_DRUM]) {
        drums_render(&S.drums, l, r, send, n);
        for (int p = 0; p < N_PADS; p++) {          /* the meters: each pad to the track that hit it */
            float pk = S.drums.d[p].peak; float *lv = &S.tlev[S.pad_track[p]];
            if (S.drums.d[p].active && pk > *lv) *lv = pk;
        }
    } else {
        float dsend[BLOCK];                        /* three distinct buffers: the outputs are __restrict */
        memset(bus, 0, fb); memset(chin, 0, fb); memset(dsend, 0, fb);
        drums_render(&S.drums, bus, chin, dsend, n);
        memset(chin, 0, fb);
    }
    LAP(PT_SND_T_DRUMS);

    /* bass */
    if (S.bass.active) {
        memset(bus, 0, fb);
        bass_render(&S.bass, bus, n);
        if (!S.mute[PT_KIND_BASS]) {
            float gv = S.bass_vol * S.tgain[S.bass_track];
            float pl = sqrtf(1.f - S.bass_pan) * gv, pr = sqrtf(S.bass_pan) * gv;
            float sn = S.bass.knob[BK_SEND] * gv, ch = S.bass.knob[BK_CHORUS] * gv;
            float pk = bus_mix(bus, l, r, send, chin, pl, pr, sn, ch, ducking, dk_g0, dk_dg, n) * gv;
            if (ch > 0.f) chorus_live = 1;
            if (pk > S.tlev[S.bass_track]) S.tlev[S.bass_track] = pk;
        }   /* muted: nothing reads the bus, so the ramp (duck_g moved on already) is not applied */
    }
    LAP(PT_SND_T_BASS);

    /* keys (CPU) */
    if (S.keys.active_count || keys_any_active(&S.keys)) {
        memset(bus, 0, fb);
        keys_render(&S.keys, bus, n);
        if (!S.mute[PT_KIND_KEYS]) {
            float pl = sqrtf(1.f - S.keys_pan), pr = sqrtf(S.keys_pan);
            float sn = S.keys.knob[KK_SEND], ch = S.keys.knob[KK_CHORUS];
            float pk = bus_mix(bus, l, r, send, chin, pl, pr, sn, ch, ducking, dk_g0, dk_dg, n);
            if (ch > 0.f) chorus_live = 1;
            if (pk > S.tlev[S.keys_track]) S.tlev[S.keys_track] = pk;
        }
    }
    /* the hardware synth's 1 kHz control update (filter envelope, LFOs); no audio passes through
     * here, the engine adds its voices after us.  Its few register writes count with the keys. */
    pt_snd_synth_hw_render_hook(n);
    LAP(PT_SND_T_KEYS);

    /* Juno chorus: the ring must keep moving while anything is in it, so run it whenever it was fed
     * recently (the chorus_t has no tail counter; 10 ms of ring is nothing to keep alive) */
    if (chorus_live || S.chorus.peak) {
        chorus_set_knobs(&S.chorus, (int32_t)(S.master[MK_CHORUS_MODE] * 32767.f), (int32_t)(S.master[MK_CHORUS_DEPTH] * 32767.f),
                         (int32_t)(S.master[MK_CHORUS_TONE] * 32767.f), 32767);
        for (int i = 0; i < n; i++) q[i] = f2s16(chin[i]);
        chorus_process_stereo(&S.chorus, q, qa, qb, n);
        int32_t pk = 0;
        for (int i = 0; i < n; i++) {
            l[i] += (float)qa[i] * (0.7f / 32768.f);
            r[i] += (float)qb[i] * (0.7f / 32768.f);
            int32_t a = qa[i] < 0 ? -qa[i] : qa[i]; if (a > pk) pk = a;
        }
        S.chorus.peak = chorus_live ? 1 : pk;
    }
    LAP(PT_SND_T_CHORUS);

    /* plate: the sends plus the wash, at half rate (24 kHz; plate_tables.h is generated for it).
     * Every second frame takes a 1-2-1 average of the last three sends into the plate's input
     * batch and reads one plate output; the frames between read the midpoint of two outputs.
     * The plate runs once per PLATE_BLOCK batch (every two render blocks), so the wet signal is
     * one batch (2.7 ms) late, which a reverb hides. */
    {
        float wash = fx_wash(&S.fx);
        float size = S.master[MK_VERB_SIZE] + (1.f - S.master[MK_VERB_SIZE]) * wash;
        float lvl = S.master[MK_VERB_LEVEL] * (1.f + 0.5f * wash);   /* the wash already feeds the whole mix in: +50% is plenty */
        float g = lvl / 32768.f;
        if (wash > 0.f) for (int i = 0; i < n; i++) send[i] += (l[i] + r[i]) * 0.5f * wash;
        /* The loop runs in frame pairs (an even frame then an odd one) on locals; a block that
         * starts on an odd frame, or ends on an even one, takes the single frame step. The
         * arithmetic per frame is unchanged, so the output is bit for bit what the per frame
         * loop with the phase test made. */
        int i = 0;
        if (PL.phase && n > 0) { plate_frame(send[0], size, g, &l[0], &r[0]); i = 1; }
        {
            float x1 = PL.x1, x2 = PL.x2;
            int pos = PL.pos, nn = PL.n, fed = PL.fed;
            int16_t prev = PL.prev, prevr = PL.prevr;
            for (; i + 1 < n; i += 2) {
                const float xe = send[i], xo = send[i + 1];
                const int16_t o = PL.out[pos], orr = PL.outr[pos];
                float w0 = (float)(prev + o) * 0.5f;      /* the even frame: the midpoint of two plate outputs */
                float w0r = (float)(prevr + orr) * 0.5f;
                x2 = x1; x1 = xe;
                float w1 = (float)o, w1r = (float)orr;    /* the odd frame: the plate output itself, and a new input */
                prev = o; prevr = orr; pos++;
                int16_t v = f2s16(0.25f * x2 + 0.5f * x1 + 0.25f * xo);
                fed |= v != 0;
                PL.in[nn++] = v;
                if (nn == PLATE_BLOCK) {
                    PL.fed = fed;
                    plate_batch(size);
                    nn = 0; pos = 0; fed = 0;
                }
                x2 = x1; x1 = xo;
                l[i] += w0 * g; r[i] += w0r * g;
                l[i + 1] += w1 * g; r[i + 1] += w1r * g;
            }
            PL.x1 = x1; PL.x2 = x2; PL.pos = pos; PL.n = nn; PL.fed = fed; PL.prev = prev; PL.prevr = prevr;
        }
        if (i < n) plate_frame(send[i], size, g, &l[i], &r[i]);
    }
    LAP(PT_SND_T_PLATE);

    /* master: level, throws, limiter */
    {
        float g = S.master[MK_LEVEL] * 1.25f;   /* 0.8 = unity */
        /* the level, the throws, DRIVE, GLUE, the limiter and the int16 output in one call (three
         * passes over the buffers with every throw off; it was seven). The limiter clamps to +-1,
         * so the convert is plain. OUT_TRIM (-4 dB) leaves the hardware keys, samples and synth
         * room: they are added to this stream after it leaves us, and with the stream at full
         * scale DROP and BREAK clipped */
        fx_process_out(&S.fx, l, r, g, lr, OUT_TRIM * 32767.f, n);
        if (S.fx.lim_gain_min < S.lim_min) S.lim_min = S.fx.lim_gain_min;
        if (S.fx.comp_gain_min < S.comp_min) S.comp_min = S.fx.comp_gain_min;
        S.peak_l = S.peak_r = S.fx.lim_block_peak;
    }
    LAP(PT_SND_T_FX);
#undef LAP
    if (prof) S.cyc.us[PT_SND_T_TOTAL] += 8u * (t0 - tstart);
    S.cyc.frames += (uint32_t)n;
    S.cyc.blocks++;
    S.pos += (uint32_t)n;

    /* the 60 Hz housekeeping of the hardware voices */
    S.tick_frames += n;
    if (S.tick_frames >= TICK_FRAMES) { S.tick_frames -= TICK_FRAMES; snd_tick(); }
}

void pt_snd_render(int16_t *lr, int frames)
{
    if (!S.inited) {   /* init belongs in pt_app_init (it reads data files and logs); render may not do that */
        memset(lr, 0, sizeof(int16_t) * 2u * (size_t)(frames > 0 ? frames : 0));
        return;
    }
    while (frames > 0) {
        int n = frames > BLOCK ? BLOCK : frames;
        render_block(lr, n);
        lr += 2 * n;
        frames -= n;
    }
}

/* ---------------------------------------------------------------- cycles */

static const char *cyc_names[PT_SND_T_COUNT] = { "drums", "bass", "keys", "chorus", "plate", "fx+out", "total" };

const pt_snd_cycles_t *pt_snd_cycles(void) { return &S.cyc; }
const char *pt_snd_cycles_name(int i) { return (i >= 0 && i < PT_SND_T_COUNT) ? cyc_names[i] : ""; }
void pt_snd_drum_cache(int on) { if (S.inited) drums_mem_enable(&S.drums, on); }
void pt_snd_cycles_reset(void) { memset(&S.cyc, 0, sizeof S.cyc); S.nan_count = 0; S.lim_min = S.comp_min = 1.f; }
uint32_t pt_snd_nan_count(void) { return S.nan_count; }
float pt_snd_limiter_min(void) { return S.inited ? S.lim_min : 1.f; }
float pt_snd_comp_gain(void) { return S.inited ? S.comp_min : 1.f; }
float pt_snd_duck_gain(void) { return S.inited ? S.duck_g : 1.f; }
void pt_snd_peaks(float *l, float *r) { if (l) *l = S.peak_l; if (r) *r = S.peak_r; }
float pt_snd_track_level(int track) { return (track >= 0 && track < PT_SND_TRACKS) ? S.tlev[track] : 0.f; }

void pt_snd_cycles_log(void)
{
    uint32_t fr = S.cyc.frames ? S.cyc.frames : 1;
    for (int i = 0; i < PT_SND_T_COUNT; i++) {
        /* 100 MHz: 100 cycles per microsecond; scaled by 1000 frames first to keep the integer math honest */
        uint32_t per_k = (uint32_t)(((uint64_t)S.cyc.us[i] * 1000u) / fr);     /* us per 1000 frames */
        pt_hal_log("snd %-7s %6u cyc/frame  (%u us over %u frames)\n", cyc_names[i], per_k / 10u, S.cyc.us[i], S.cyc.frames);
    }
}
