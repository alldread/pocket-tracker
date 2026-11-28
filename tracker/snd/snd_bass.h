/*
 * snd_bass.h: the BASS instrument. One monophonic Minimoog-style voice: two polyBLEP oscillators
 * (saw to square to narrow pulse, a fixed seven cent detune between them) plus a square sub
 * oscillator one octave down, a four-pole transistor ladder filter (Huovilainen's model, 2x
 * oversampled, tanh in every stage) swept by its own envelope, an amplitude envelope, glide,
 * last-note priority with single-trigger legato. Ported from keeb-groovebox src/bass.c (SOURCE.txt).
 *
 * Pocket changes: 48 kHz; the ladder coefficients and the glide are computed once per block and the
 * cutoff coefficient is interpolated across the block (the groovebox called expf per sample).
 *
 * Knobs (0..1):  cutoff  res  env  decay  glide  sub  wave  drive  level  send  chorus
 */
#ifndef PT_SND_BASS_H
#define PT_SND_BASS_H

#include "snd_common.h"

#define BS_HELD 16
#define BASS_PARAMS 11
enum { BK_CUTOFF, BK_RES, BK_ENV, BK_DECAY, BK_GLIDE, BK_SUB, BK_WAVE, BK_DRIVE, BK_LEVEL, BK_SEND, BK_CHORUS };

typedef struct {
    float knob[BASS_PARAMS];
    float bend;                  /* semitones, from the tracker's pitch command */
    /* notes */
    int held[BS_HELD], n_held;   /* midi notes held, oldest first; the last one sounds */
    int gate;
    float midi_target, midi_cur;
    /* oscillators */
    float ph1, ph2, ph_sub;
    /* envelopes: 0 idle, 1 attack, 2 decay/sustain, 3 release */
    float fenv, aenv; int fstage, astage;
    /* ladder */
    float st[4], dl[6], th[4];
    float tune, resq;
    hp1_t dc;
    float cur_hz;                /* the cutoff after the envelope, last block */
    int active;                  /* sounding (gate or release tail) */
    /* knob derived values, made once in bass_set (musl's expf runs on software double on the
     * Pocket, about a thousand cycles a call; the block used to make seven of them) */
    float c_d_c;                 /* amp and filter decay coefficient */
    float c_drive_g, c_out_g;    /* ladder input gain, output gain */
    float c_base_hz;             /* cutoff knob in Hz */
    float c_gl_ms;               /* glide in ms */
    float c_hz_midi, c_hz;       /* the last midi2hz argument and its result */
    int c_dirty;                 /* a knob moved: refresh the values above at the next block */
} bass_t;

extern const char *bass_param_names[BASS_PARAMS];

void bass_init(bass_t *b);
float bass_default(int param);
void bass_set(bass_t *b, int param, float v);
void bass_note_on(bass_t *b, int midi, float vel);
void bass_note_off(bass_t *b, int midi);
void bass_all_off(bass_t *b);
/* Render n (<= BLOCK) frames of mono output, added to out. */
void bass_render(bass_t *b, float *out, int n);
float bass_cutoff_hz(const bass_t *b);
float bass_decay_sec(const bass_t *b);
float bass_glide_ms(const bass_t *b);

#endif
