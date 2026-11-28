/*
 * snd_keys_hw.h: KEYS on the hardware mixer, zero CPU per sample.
 *
 * At init the wavetable block is baked into a bank of single-cycle waves (256 samples each) in the
 * mixer pool: every table x KHW_MORPHS morph positions x every mip level. A note is one looped mixer
 * voice playing the wave whose level fits the pitch, at rate = frequency x 256 Hz; the 60 Hz tick
 * runs the ADSR as volume updates (pt_hal_mix_set) and the tape stop's rate ramp.
 *
 * The trade-off against the CPU engine (snd_keys.c): no unison, no tone or track filter, no
 * continuous morph (eight fixed positions), and the envelope moves in 16.7 ms steps (the mixer's own
 * volume ramp smooths each step, so it does not click, but a 1 ms pluck becomes a 17 ms one). In
 * return the polyphony is the mixer's: KHW_VOICES notes at once for nothing.
 *
 * Rates: a 256-sample wave at C8 (4186 Hz) asks the mixer for a 1.07 MHz source rate (a 16.16 ratio
 * of 22.3). If the hardware caps the ratio, the top notes will come out low; measure on the first
 * hardware build (docs/SOUND.md).
 */
#ifndef PT_SND_KEYS_HW_H
#define PT_SND_KEYS_HW_H

#include <stdint.h>
#include "wavetable.h"

#define KHW_MORPHS 8
#define KHW_VOICES 8
#define KHW_MAX_TABLES 8
#define KHW_WAVE 256

typedef struct {
    int active;
    int hw;                 /* mixer voice */
    int id;                 /* owner (track) */
    float midi, bend;
    float vel;              /* 0..1 */
    float level, pan;       /* knobs at note on */
    float gain;             /* track volume 0..1 */
    int stage;              /* 1 attack, 2 decay, 3 sustain, 4 release */
    float env;
    float a_step, d_c, s_lvl, r_c;  /* per tick */
    int rate_hz;
    int table, morph, lvl;
    uint32_t age;
} khw_voice_t;

typedef struct {
    int16_t *bank;          /* in the mixer pool */
    const uint8_t *blk;     /* the wavetable block the bank came from */
    int n_tables, levels, frames;
    int ok;
    khw_voice_t v[KHW_VOICES];
    int muted;
    float duck;             /* the kick ducker's gain on every voice, 1 = none */
    float rate_mul;
    uint32_t age_counter;
    int bank_bytes;
} keyshw_t;

/* Bake the bank from a valid wavetable engine's block. Returns 1 when the bank is in the pool. */
int keyshw_init(keyshw_t *k, const wt_engine_t *wt);
/* knobs: the KEYS_PARAMS array (table, morph, unison, tone, env, cutoff, res, level, ...). */
int keyshw_note_on(keyshw_t *k, int id, float midi, int vel, const float *knobs);
void keyshw_note_off(keyshw_t *k, int id);
void keyshw_all_off(keyshw_t *k);
void keyshw_bend(keyshw_t *k, int id, float semis);
void keyshw_set_volume(keyshw_t *k, int id, float vol01);
void keyshw_set_pan(keyshw_t *k, int id, float pan01);
void keyshw_mute(keyshw_t *k, int on);
/* The kick ducker's gain (pt_snd.c duck_chip, once per block): every voice's volume takes it; a
 * move under 1/256 is skipped unless it is the return to exactly 1. */
void keyshw_set_duck(keyshw_t *k, float gain01);
void keyshw_tick(keyshw_t *k, float rate_mul);
int keyshw_active(const keyshw_t *k);

#endif
