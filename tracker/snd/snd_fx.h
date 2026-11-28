/*
 * snd_fx.h: the performance throws on the master bus, and the master limiter.
 *
 *   PT_FX_FILTER_SWEEP  a resonant lowpass over the master that sweeps from 18 kHz down to 150 Hz
 *                       over 2.5 s while held, and back up over 0.6 s when let go
 *   PT_FX_TAPE_STOP     the master is read back from a ring at a rate that ramps 1 -> 0 over 1.2 s
 *                       (pitch and speed fall together); letting go spins back up over 0.25 s.
 *                       The hardware mixer voices (samples, hardware keys) follow through
 *                       fx_tape_rate(): the glue multiplies their rates on the 60 Hz tick.
 *   PT_FX_STUTTER       the first 1/16 (at the tempo; the division is a master knob) after the
 *                       throw is captured and repeated until let go, 32-sample fades at the edges
 *   PT_FX_REVERB_WASH   fx_wash() ramps 0 -> 1 in 0.4 s and back in 1.5 s; the glue sends the
 *                       whole master into the plate by that amount and opens the plate up
 *   PT_FX_DELAY_THROW   a tempo synced feedback delay (a dotted 1/8 at the tempo, a plain 1/8
 *                       below 66 bpm): the master is fed in while held (the send ramps in over
 *                       5 ms), 60 % feedback through a 4 kHz one pole, wet at -6 dB. Letting go
 *                       closes the send over 5 ms and the tail rings on by itself until it is
 *                       gone (about 4 s); the ring is only written while the delay is live
 *   PT_FX_LOW_CUT       a high pass over the master that sweeps up from 20 Hz to 400 Hz over
 *                       1 s while held (the lows fall away), back down over 0.5 s when let go
 *   PT_FX_HIGH_CUT      a low pass over the master that sweeps down from 20 kHz to 500 Hz over
 *                       1 s while held (the highs fall away), back up over 0.4 s when let go
 *   limiter             a peak limiter with an instant attack and a 150 ms release at -0.45 dB,
 *                       then a hard clip, so no throw (or anything else) can wrap the int16 output
 *
 * And the two mix bus blocks of 2026-10-21, between the tape stop and the limiter:
 *   GLUE (comp_block)   a bus compressor: block RMS over both channels in dB (fast_log2f), a dB
 *                       envelope with a 10 ms attack and a 120 ms release, a 6 dB soft knee, 3:1,
 *                       the threshold from the GLUE knob (-6 dB at 0+ down to -24 dBFS RMS at 1,
 *                       -13.2 at the shipped 0x66), makeup so a -14 dBFS RMS drop keeps its level,
 *                       the gain from fast_exp2f and ramped linearly across the block. 0 = bypass
 *   TILT, AIR (tone_block)  three first order shelves in cascade per channel: a 200 Hz low shelf
 *                       and a 4 kHz high shelf moving against each other by up to 6 dB (TILT,
 *                       0x80 flat), and an 8 kHz high shelf up to +6 dB (AIR). A first order
 *                       shelf gives half its gain (in dB) at the corner and the full gain two
 *                       octaves past it. Coefficients are made when a knob moves (fx_set_tone);
 *                       flat = bypass by one compare
 *
 * All switches ramp, nothing clicks. Float, 48 kHz, in place, up to BLOCK frames a call.
 */
#ifndef PT_SND_FX_H
#define PT_SND_FX_H

#include "snd_common.h"
#include "pt_snd.h"      /* the PT_FX_* ids (from trk/track_kinds.h when it exists) */

#define FX_TAPE_RING 65536      /* frames (1.36 s), power of two */
#define FX_TAPE_MASK (FX_TAPE_RING - 1)
#define FX_STUT_RING 32768      /* frames (0.68 s): a 1/4 note down to 88 bpm */
#define FX_STUT_FADE 32
#define FX_DLY_RING 32768       /* mono int16 frames (0.68 s, 64 KB): a dotted 1/8 down to 66 bpm */
#define FX_DLY_MASK (FX_DLY_RING - 1)
#define FX_DLY_FB 0.6f          /* feedback */
#define FX_DLY_WET 0.5f         /* the echo's level (-6 dB) */
#define FX_LC_RES 0.3f          /* low cut resonance: a touch, the svf's k = 1.43 */
#define FX_HC_RES 0.3f          /* high cut: about Butterworth (k = 1.43), no peak */
#define FX_LIMIT 0.95f

typedef struct {
    int on[PT_FX_THROW_COUNT];
    /* filter sweep */
    float filt_pos;             /* 0 = open, 1 = fully swept */
    float filt_hz_set;
    svf_t fl, fr;
    /* low cut (high pass up) and high cut (low pass down) */
    float lc_pos, lc_hz_set;    /* 0 = 20 Hz (off), 1 = 400 Hz */
    svf_t lcl, lcr;
    float hc_pos, hc_hz_set;    /* 0 = 20 kHz (off), 1 = 500 Hz */
    svf_t hcl, hcr;
    /* delay throw */
    int dly_active;             /* 1 while held or while the tail rings; the ring is only touched then */
    int dly_len;                /* frames, set when the throw goes on */
    int dly_quiet;              /* frames of near silence read back since the send closed */
    uint32_t dly_w;             /* write index */
    uint32_t dly_fill;          /* frames written since the throw went on (reads before dly_len are silence) */
    float dly_send;             /* 0 closed .. 1 open, ramps */
    float dly_lp;               /* the feedback path's one pole state */
    float dly_lp_c;             /* its coefficient */
    int16_t dly_ring[FX_DLY_RING];
    /* tape stop */
    int tape_state;             /* 0 off, 1 slowing, 2 stopped, 3 spinning up */
    float tape_rate;
    uint32_t tape_w;            /* write index */
    uint32_t tape_r;            /* read position, Q16 frames */
    float tape_l[FX_TAPE_RING], tape_r_buf[FX_TAPE_RING];
    /* stutter */
    int stut_len, stut_fill, stut_pos;
    float stut_mix;             /* 0 live .. 1 slice */
    int16_t stut_l[FX_STUT_RING], stut_r[FX_STUT_RING];
    /* wash */
    float wash;
    /* limiter */
    float lim_env, lim_rel;
    float lim_gain_min;         /* the most reduction applied in the last block, for a meter */
    float lim_block_peak;       /* output peak of the last block, after the gain */
    /* GLUE: the bus compressor */
    int comp_on;                /* 0 = bypass (the GLUE knob at 0) */
    float comp_thr_db;          /* threshold, dBFS RMS */
    float comp_makeup_db;
    float comp_makeup_g;        /* the makeup as a linear gain, made when the knob moves */
    float comp_att_k, comp_rel_k;   /* log2 of the per frame envelope decay: coef = 1 - 2^(k n) */
    float comp_env_db;          /* the detector's envelope, dB */
    float comp_gain;            /* the net gain (reduction x makeup) at the end of the last block (linear) */
    float comp_red;             /* the reduction alone at the end of the last block (1 = none) */
    float comp_gain_min;        /* the deepest reduction inside the last block (makeup left out), for a meter */
    /* TILT and AIR: three first order shelves in cascade per channel (200 Hz low, 4 kHz high, 8 kHz high) */
    int tone_on;                /* 0 = flat = bypass */
    float tone_k[3];            /* tan(pi fc / fs) per shelf, set at init */
    float tone_b0[3], tone_b1[3], tone_a1[3];   /* y = b0 x + b1 x1 - a1 y1 per shelf */
    float tone_l[4], tone_r[4]; /* per channel: the input's last sample, then each shelf's last output */
    /* SPREAD: the highs of the mid (above 1.5 kHz) delayed 9 ms and added to the side with the knob's
     * weight: L = m + s', R = m - s'. The mono sum is the input exactly (the delayed copy cancels),
     * the stereo picture opens at the top. One high pass, one 512 frame ring. 0 = bypass */
    int spread_on;
    float spread_w;
    hp1_t spread_hp;
    float spread_ring[512];
    int spread_wi;
    /* DRIVE: a soft clipper (fast_sat) on the bus before the glue: x * g into the curve, then
     * 1 / sqrt(g) out, so the loud peaks (the kick) round off while the body gains. 0 = bypass */
    int drive_on;
    float drive_g, drive_out;
    /* settings */
    float tempo;
    int stut_div;               /* 4, 8, 16, 32 */
} fx_t;

void fx_init(fx_t *f);
void fx_throw(fx_t *f, int id, int on);
void fx_set_tempo(fx_t *f, float bpm);
void fx_set_stutter_div(fx_t *f, int div);
/* GLUE 0..1: 0 bypasses the compressor; the threshold runs -6 .. -24 dBFS RMS (law in snd_fx.c). */
void fx_set_glue(fx_t *f, float v01);
/* TILT 0..1 (0.5 flat, +-6 dB between the 200 Hz and 4 kHz shelves) and AIR 0..1 (0 .. +6 dB at
 * 8 kHz). Coefficients are computed here, never per block. */
void fx_set_tone(fx_t *f, float tilt01, float air01);
void fx_set_spread(fx_t *f, float v01);     /* 0 off .. 1 full: the delayed highs at 0.7 on the side */
void fx_set_drive(fx_t *f, float v01);      /* 0 off .. 1: x 1 + 2.5 v into the soft clipper */
void spread_block_test(fx_t *f, float *l, float *r, int n);   /* the two blocks alone, for the tests */
void drive_block_test(fx_t *f, float *l, float *r, int n);
/* The throws then the limiter, in place. */
void fx_process(fx_t *f, float *l, float *r, int n);
/* The same with the master level applied first (pre) and, when lr is given, the limited output
 * written there as interleaved int16 scaled by ot (l / r then stay pre limiter). One pass fewer
 * over the buffers each; the samples are the same. */
void fx_process_out(fx_t *f, float *l, float *r, float pre, int16_t *lr, float ot, int n);
/* 1 = normal; the tape stop's current speed for the hardware voices. */
float fx_tape_rate(const fx_t *f);
/* 0..1 reverb wash amount. */
float fx_wash(const fx_t *f);
int fx_active(const fx_t *f, int id);
/* The delay throw's current length in frames (set when it is thrown), for the tests. */
int fx_delay_len(const fx_t *f);

#endif
