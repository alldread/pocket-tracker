/*
 * snd_sample.h: the SAMPLE engine, played by the hardware mixer through the HAL (pt_hal_mix_*).
 * Costs no CPU per sample: a note is one pt_hal_mix_play; the 60 Hz tick does releases, decays,
 * chokes and the tape stop's rate ramp with pt_hal_mix_set.
 *
 * The kit is one data file (snd_kit.h, written by tools/pack_kit.py). At load the PCM is copied into
 * the mixer pool (pt_hal_mix_alloc); if the pool is full the voices read the data file in place.
 *
 * Knobs per sample (0..1, 0.5 = stock):
 *   tune   +-12 semitones      fine   +-1 semitone      level      pan
 *   choke  0.5 = the kit's group; otherwise group round(v * 8) (0 = none)
 *   loop   0.5 = as the kit says; below 0.25 off, above 0.75 on (whole file when the kit has no points)
 *   gate   above 0.5 the sample stops at note off (looped samples always do)
 *   decay  0.5 = none; below it a volume decay from the tick, 1.5 s at 0.25 down to 50 ms at 0
 */
#ifndef PT_SND_SAMPLE_H
#define PT_SND_SAMPLE_H

#include <stdint.h>
#include "snd_kit.h"

#define SMP_VOICES 32
#define SMP_PARAMS 8
enum { SK_TUNE, SK_FINE, SK_LEVEL, SK_PAN, SK_CHOKE, SK_LOOP, SK_GATE, SK_DECAY };

typedef struct {
    pt_kit_entry_t e;
    const int16_t *pcm;         /* in the pool, or in the data file */
} smp_inst_t;

typedef struct {
    int active;
    int hw;                     /* mixer voice index */
    int inst, track;
    int choke;
    int gated;                  /* stops at note off */
    int releasing;
    float vol;                  /* 0..1 before mute and release */
    float decay_mul;            /* per tick, 1 = none */
    float pan;                  /* 0..1 */
    int rate_hz;
    uint32_t age;
} smp_voice_t;

typedef struct {
    int count;
    char name[21];
    smp_inst_t inst[PT_KIT_MAX];
    smp_voice_t v[SMP_VOICES];
    int muted;
    float rate_mul;             /* the tape stop's multiplier last applied */
    uint32_t age_counter;
    int pool_bytes;             /* how much of the mixer pool the kit took (0 = playing in place) */
} sample_t;

extern const char *sample_param_names[SMP_PARAMS];

void sample_init(sample_t *s);
float sample_default(int param);
/* Attach a kit (the data file's bytes). Returns the sample count or -1. */
int sample_load_kit(sample_t *s, const void *data, int len);
/* Play instrument inst at MIDI note (relative to its root), vel 1..127, on behalf of track, with the
 * eight knobs. Returns the mixer voice or -1. */
int sample_note_on(sample_t *s, int inst, int note, int vel, int track, const float *knobs, float bend);
void sample_note_off(sample_t *s, int track);
void sample_all_off(sample_t *s);
void sample_bend(sample_t *s, int track, float semis);
void sample_set_volume(sample_t *s, int track, float vol01);
/* Scale the volume of the track's sounding voices by k (the mixer fader moved). */
void sample_scale_volume(sample_t *s, int track, float k);
void sample_set_pan(sample_t *s, int track, float pan01);
void sample_mute(sample_t *s, int on);
/* 60 Hz: releases, decays, voice reclaim; rate_mul is the tape stop's multiplier (1 = none). */
void sample_tick(sample_t *s, float rate_mul);
int sample_active(const sample_t *s);

#endif
