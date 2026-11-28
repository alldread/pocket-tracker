/*
 * pt_snd.h: everything the tracker calls on the sound side.
 *
 * The contract the tracker (trk/) declares in trk/track_kinds.h is included when it exists; the same
 * names are declared here otherwise so snd/ builds and tests on its own. Everything below that line
 * is extra: init, mute groups, the generic parameter view for the INSTRUMENT screen, the master
 * knobs, kit and wavetable loading, and the cycle counter.
 *
 * Threading: pt_snd_render, pt_snd_note_on/off and pt_snd_param run in the audio context (inside
 * pt_app_render). pt_snd_fx_throw may come from the 60 Hz tick; it only flips flags that the render
 * ramps, so that is safe. The 60 Hz housekeeping of the hardware voices (envelopes, releases, tape
 * rate) runs from inside pt_snd_render every 800 frames, so nobody has to call a tick.
 */
#ifndef PT_SND_H
#define PT_SND_H

#include <stdint.h>

#if defined(__has_include)
#  if __has_include("../trk/track_kinds.h")
#    include "../trk/track_kinds.h"
#    define PT_SND_HAVE_TRACK_KINDS 1
#  elif __has_include("trk/track_kinds.h")
#    include "trk/track_kinds.h"
#    define PT_SND_HAVE_TRACK_KINDS 1
#  endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PT_SND_HAVE_TRACK_KINDS
enum { PT_KIND_DRUM = 0, PT_KIND_BASS, PT_KIND_KEYS, PT_KIND_SAMPLE, PT_KIND_SYNTH, PT_KIND_MIDI_OUT, PT_KIND_COUNT };
enum { PT_MK_VERB_SIZE = 0, PT_MK_VERB_TONE, PT_MK_VERB_PRE, PT_MK_VERB_LEVEL, PT_MK_CHORUS_MODE, PT_MK_CHORUS_DEPTH,
       PT_MK_CHORUS_TONE, PT_MK_LEVEL, PT_MK_STUTTER, PT_MK_DUCK, PT_MK_DUCK_REL, PT_MK_DUCK_SYN, PT_MK_GLUE, PT_MK_TILT,
       PT_MK_AIR, PT_MK_WIDE, PT_MK_SPREAD, PT_MK_DRIVE, PT_MK_COUNT };
#define PT_MASTER_KNOBS 24
static inline uint8_t pt_master_default_byte(int i)
{
    static const uint8_t def[PT_MK_COUNT] = { 0x80, 0x80, 0x1A, 0x99, 0x26, 0x80, 0xB3, 0xCC, 0x80, 0x80, 0x66, 0xFF, 0x80, 0x80, 0x00, 0x99, 0x00, 0x66 };
    return (i >= 0 && i < PT_MK_COUNT) ? def[i] : 0;
}
enum { PT_PARAM_USER0 = 0, PT_PARAM_USER15 = 15, PT_PARAM_PITCH = 0x40, PT_PARAM_VOLUME = 0x41, PT_PARAM_PAN = 0x42, PT_PARAM_MUTE = 0x43, PT_PARAM_TRACK_VOL = 0x44 };
enum { PT_FX_FILTER_SWEEP = 0, PT_FX_TAPE_STOP, PT_FX_STUTTER, PT_FX_REVERB_WASH, PT_FX_DELAY_THROW, PT_FX_LOW_CUT, PT_FX_HIGH_CUT, PT_FX_THROW_COUNT };
void pt_snd_note_on(int kind, int inst, int note, int vel, int track);
void pt_snd_note_off(int track);
void pt_snd_param(int kind, int inst, int param, int value);
void pt_snd_fx_throw(int id, int on);
void pt_snd_render(int16_t *lr, int frames);
float pt_snd_track_level(int track);
#endif

/* ---- the values pt_snd_param takes (int, from the tracker) ----
 * PT_PARAM_USER0..15: 0..255 for the knob's 0..1 (0x80 is the stock middle). Out of range is clamped.
 * PT_PARAM_PITCH: 1/256 semitone, signed.  PT_PARAM_VOLUME: 0..127.  PT_PARAM_PAN: -64..63.
 * PT_PARAM_MUTE: 1 / 0 for the whole kind (the group).
 * For the four performance params `inst` is the TRACK the voice is on (the prototype has no track
 * argument); for the user slots it is the instrument. */

#define PT_SND_PARAMS 16        /* parameter slots per instrument */
#define PT_SND_MAX_INST 32      /* instruments per kind */
#define PT_SND_TRACKS 16
#define PT_SND_DATA_KIT 0       /* pt_hal_data_file slots: kit.bin, data/wavetables.bin */
#define PT_SND_DATA_WAVETABLES 1

/* Call from pt_app_init (it reads the data files, takes pool memory and logs, none of which the
 * audio context may do). Before it runs every other call here is a no-op and render writes silence. */
void pt_snd_init(void);
void pt_snd_all_off(void);

/* Mute groups: one per kind (drums, bass, keys, samples, the hardware synth; midi is a stub). */
void pt_snd_mute(int group, int on);
int  pt_snd_muted(int group);

/* The generic parameter view: count and names per kind, values 0..1 per instrument. */
int   pt_snd_param_count(int kind);
const char *pt_snd_param_name(int kind, int i);
float pt_snd_param_get(int kind, int inst, int i);
void  pt_snd_param_set(int kind, int inst, int i, float v01);
const char *pt_snd_inst_name(int kind, int inst);   /* drum pad names, kit sample names, "" otherwise */

/* Master knobs (the plate, the Juno chorus, the stutter division, the level), 0..1. */
int   pt_snd_master_count(void);
const char *pt_snd_master_name(int i);
float pt_snd_master_get(int i);
void  pt_snd_master_set(int i, float v01);
void  pt_snd_set_tempo(float bpm);          /* the stutter length follows it */
int   pt_snd_fx_active(int id);

/* Data: a kit (snd_kit.h) and a wavetable block (wavetable.h). Init loads them from the data file
 * slots above when the HAL has them; these let the tracker swap them later. */
int pt_snd_load_kit(const void *data, int len);         /* sample count or -1 */
int pt_snd_load_wavetables(const void *data, int len);  /* 1 on success */
int pt_snd_kit_count(void);
const char *pt_snd_kit_name(void);
int pt_snd_wavetable_count(void);
const char *pt_snd_wavetable_name(int i);
int pt_snd_keys_hw_ready(void);                         /* the hardware keys bank is in the pool */

/* Cycle counter: microseconds spent per engine (pt_hal_us around each render) and the frames rendered
 * since the last reset. On the Pocket cycles per frame = us * 100 / frames. */
enum { PT_SND_T_DRUMS, PT_SND_T_BASS, PT_SND_T_KEYS, PT_SND_T_CHORUS, PT_SND_T_PLATE, PT_SND_T_FX, PT_SND_T_TOTAL, PT_SND_T_COUNT };
typedef struct {
    uint32_t us[PT_SND_T_COUNT];
    uint32_t frames;
    uint32_t blocks;
} pt_snd_cycles_t;
const pt_snd_cycles_t *pt_snd_cycles(void);
const char *pt_snd_cycles_name(int i);
void pt_snd_cycles_reset(void);
void pt_snd_drum_cache(int on);     /* 0: every drum hit synthesized, none played from the pads' memory (A/B renders) */
void pt_snd_cycles_log(void);
unsigned pt_snd_note_count(void);   /* diagnostics: note_on calls so far */
int pt_snd_hw_queued(void);         /* hardware voice events waiting for the audio queue (diagnostics, tests) */
int pt_snd_is_inited(void);   /* one pt_hal_log line per engine */

/* Health, for the tests and a debug screen: NaNs seen on the master since the last cycles reset
 * (should stay 0), and the deepest limiter gain since then (1.0 = it never had to act). */
uint32_t pt_snd_nan_count(void);
float    pt_snd_limiter_min(void);
float    pt_snd_comp_gain(void);         /* the deepest GLUE gain reduction since the last reset (1.0 = idle; the makeup is left out, so 0.5 is 6 dB of reduction) */
float    pt_snd_duck_gain(void);         /* the ducker's gain on the bass and CPU keys at the end of the last block */
void     pt_snd_peaks(float *l, float *r);   /* last block's output peaks, 0..1 */

/* ---- hardware synth (snd_synth_hw.c, owner: the FPGA synth agent, 2026-10-20) ----
 * The SYNTH kind on the FPGA voice engine (openfpgaOS synth_engine.v, HW_FEATURES bit 31).
 * Wired in pt_snd.c: pt_snd_init() calls pt_snd_synth_hw_init(), render_block() runs the render
 * hook, and PT_KIND_SYNTH notes, knobs, bend, volume, pan and mute go to the calls below.  Without
 * the feature bit (or on the host) every call is a no-op and the kind is silent; it never falls
 * back to the CPU model. */
int  pt_snd_synth_hw_init(void);                      /* 1 when the engine is present and loaded */
int  pt_snd_synth_hw_ready(void);
void pt_snd_synth_hw_note_on(int inst, int note, int vel, int track, const float *knobs16);
void pt_snd_synth_hw_note_off(int track);
void pt_snd_synth_hw_all_off(void);
void pt_snd_synth_hw_bend(int track, float semis);
void pt_snd_synth_hw_set_volume(int track, float vol01);
void pt_snd_synth_hw_set_pan(int track, float pan01);
void pt_snd_synth_hw_mute(int on);
void pt_snd_synth_hw_render_hook(int frames);         /* runs the 1 kHz modulation update */
void pt_snd_synth_hw_lfo(float vibrato_hz, float vibrato_semi, float wobble_hz, float wobble_raw);
int  pt_snd_synth_hw_param_count(void);
const char *pt_snd_synth_hw_param_name(int i);
float pt_snd_synth_hw_param_default(int i);              /* the lead the INSTRUMENT screen starts from */
void pt_snd_synth_hw_set_knobs(int inst, const float *knobs16);   /* rebuild the instrument's sounding voices */
int  pt_snd_synth_hw_active(void);
int  pt_snd_synth_hw_latency_samples(void);
void pt_snd_synth_hw_diag(int on);                       /* the diagnostics note: the default lead at E5 on track 15 */
void pt_snd_synth_hw_set_duck(float gain01);          /* the kick ducker's gain on every voice (1/256 dead band) */
void pt_snd_synth_hw_set_wide(float w01);             /* WIDE: new notes take a left and a right twin voice */
/* ---- end hardware synth ---- */

#ifdef __cplusplus
}
#endif
#endif
