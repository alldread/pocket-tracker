/*
 * snd_keys.h: the KEYS instrument on the CPU. Four voices of the OP-1 project's wavetable engine
 * (fixed point, wavetable.c) rendered straight at 48 kHz, each with its own ADSR, summed and run
 * through one resonant lowpass for the track. Shaped after keeb-groovebox src/synth.c (SOURCE.txt);
 * the groovebox rendered at 88.2 kHz and decimated 2:1, the Pocket skips that: the tables were cut
 * for 48 kHz (tools/gen_wavetables.py, FMAX 22 kHz) so no oversampling is needed.
 *
 * Knobs (0..1): table morph unison tone env cutoff res level send chorus engine
 *   env     0 plucky (1 ms, 200 ms, 0.25, 80 ms) .. 1 pad (600 ms, 1 s, 1.0, 1.9 s)
 *   engine  below 0.5 this CPU engine, 0.5 and up the hardware mixer (snd_keys_hw.c): the glue routes
 *
 * Tables: the data file data/wavetables.bin (six tables: basic, pwm, vocal, fold, pd, fm). Without
 * it the engine builds the "basic" table (sine, triangle, saw, square, pulse) at init so the KEYS
 * always make a sound.
 */
#ifndef PT_SND_KEYS_H
#define PT_SND_KEYS_H

#include "snd_common.h"
#include "wavetable.h"

#define KEYS_VOICES WT_VOICES
#define KEYS_PARAMS 11
enum { KK_TABLE, KK_MORPH, KK_UNISON, KK_TONE, KK_ENV, KK_CUTOFF, KK_RES, KK_LEVEL, KK_SEND, KK_CHORUS, KK_ENGINE };

/* The built-in block: header + directory + 1 table x WT_LEVELS x WT_FRAMES x WT_FRAME_LEN int16. */
#define KEYS_BUILTIN_BYTES (32 + WT_MAX_TABLES * 32 + WT_LEVELS * WT_FRAMES * WT_FRAME_LEN * 2)

typedef struct {
    int active;
    int id;            /* owner id for note-off (the track) */
    float midi, vel, bend;
    uint32_t inc;      /* Q32 phase increment at 48 kHz for midi + bend */
    int stage;         /* 0 idle, 1 attack, 2 decay, 3 sustain, 4 release */
    float env;
    float a, d, s, r;  /* per-sample coefficients (a, d, r) and the sustain level */
    uint32_t age;
} keys_voice_t;

typedef struct {
    wt_engine_t wt;
    keys_voice_t v[KEYS_VOICES];
    float knob[KEYS_PARAMS];
    uint32_t age_counter;
    svf_t filt;
    float filt_hz, filt_res;    /* what the filter is set to, so svf_set runs only on a change */
    int active_count;
} keys_t;

extern const char *keys_param_names[KEYS_PARAMS];

/* wtblock may be 0: then the built-in basic table is built into builtin (KEYS_BUILTIN_BYTES) and used. */
void keys_init(keys_t *s, const void *wtblock, uint8_t *builtin);
/* Attach another table block (the data file) after init; returns 1 if it was valid. */
int keys_attach(keys_t *s, const void *wtblock);
float keys_default(int param);
void keys_set(keys_t *s, int param, float v);
/* Start a voice owned by id. Returns the voice index. */
int keys_note_on(keys_t *s, int id, float midi, float vel);
/* Release every voice with this id. */
void keys_note_off(keys_t *s, int id);
void keys_all_off(keys_t *s, int hard);
/* Pitch offset in semitones for the voices owned by id. */
void keys_bend(keys_t *s, int id, float semis);
/* Render n (<= BLOCK) frames of mono output, added to out. */
void keys_render(keys_t *s, float *out, int n);
/* Voices sounding (held or releasing). */
int keys_any_active(const keys_t *s);
/* Build the basic table block (sine -> triangle -> saw -> square -> pulse, 7 mip levels) into dst. */
void keys_builtin_block(uint8_t *dst);

#endif
