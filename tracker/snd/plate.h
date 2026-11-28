/*
 * plate: a Dattorro plate reverb in fixed point, first written for a Blackfin DSP target.
 *
 * J. Dattorro, "Effect Design Part 1: Reverberator and Other Filters", J. Audio Eng. Soc. 45(9),
 * 1997, Fig. 1: input DC blocker and bandwidth lowpass, predelay, four input diffusion allpasses,
 * then a "tank" of two cross-coupled halves, each: modulated allpass -> delay -> damping lowpass
 * -> decay gain -> allpass -> delay. The output is his two channels: 7 taps on the tank each
 * (the port summed the left 7 only until 2026-10-21; plate_process still gives that).
 * Lengths are his, scaled from 29,761 Hz to 48,000 Hz (plate_tables.h, made by
 * tools/gen_plate_tables.py; Pocket Tracker port of the keeb-groovebox / OP-1 block, see SOURCE.txt).
 *
 * Knobs (the OP-1 passes int16 0..32767; the Spring page we borrow caps blue and green at 16,448
 * and white at 16,384, docs/firmware-map.md 5.):
 *   blue   size:  tank delay lengths 0.2x .. 1.0x of Dattorro's, and the loop decay 0.30 .. 0.85
 *                 with them, so the knob runs from a small bright room to a long plate.
 *   green  tone:  damping lowpass in the tank, 500 Hz (dark) .. 16 kHz (bright)
 *   white  predelay: 0 .. 120 ms in 32 steps of 3.7 ms (the UI moves white in steps of 512)
 *   orange mix:   0 = dry only, middle = both at full, top = wet only
 *
 * Length changes without clicks (the Phase 3 follow-up, 2026-10-10): the two modulated
 * allpasses glide (interpolated reads, slewed length). Every other line, and every output tap,
 * has a whole-sample delay; when its target changes it is moved by a crossfade: for
 * PLATE_FADE_BLOCKS blocks the line is read at the old and the new delay and the two are blended
 * with a Q15 ramp. At most PLATE_FADE_LINES lines and PLATE_FADE_TAPS taps move per fade, round
 * robin, so the extra cost per block is bounded; a turn of the knob leaves the lines slightly out
 * of step with each other for a few tens of milliseconds, which is inaudible, instead of
 * clicking once per sample step as the first build did.
 *
 * Memory: every delay line is a power-of-two ring in one int16 block of PLATE_LINES_SAMPLES
 * samples that the caller supplies (on the OP-1: SDRAM at 0x01E10000, zero-filled at boot by the
 * patch; on the host: a static array). One sample counter indexes every line, so a write is
 * line[t & mask] and a read of delay n is line[(t - n) & mask]: no per-line pointers, no wrap
 * tests, and no access can leave the block.
 *
 * Fixed point: samples Q15 int16 between stages, saturated by every stage (the Blackfin's
 * fractional multiply and saturating add do that in one instruction each, dsp/common/fix.h);
 * filter states Q23 where a small coefficient needs the precision; delay lengths in whole
 * samples, or Q16 samples for the two modulated allpasses. No floats.
 */
#ifndef PLATE_H
#define PLATE_H

#include <stdint.h>

#include "fix.h"

#define PLATE_BLOCK 64 /* samples per plate_process call (the OP-1 engine's block, map 2.) */
#define PLATE_TAPS 14  /* output taps: Dattorro's left channel (the first 7 in the table) and his right (the other 7), 2026-10-21 */

/* Crossfades of whole-sample delays (see above). */
#define PLATE_FADE_BLOCKS 4 /* 256 samples = 5.8 ms per fade */
#define PLATE_FADE_LINES 2  /* lines moved per fade (of the 7 whole-sample lines) */
#define PLATE_FADE_TAPS 3   /* taps moved per fade (of PLATE_TAPS: five fades move all 14) */
#define PLATE_FADE_SAMPLES (PLATE_FADE_BLOCKS * PLATE_BLOCK)
/* Q23 ramp step per sample: sample 0 reads 0, the last sample reads 32767 (checked in plate_test). */
#define PLATE_FADE_STEP ((32767 * 256 + (PLATE_FADE_SAMPLES - 2)) / (PLATE_FADE_SAMPLES - 1))

/* Ring sizes (samples, powers of two) and where each line starts in the block. The sizes leave
 * room for the longest length plus the LFO excursion plus one sample for interpolation. */
#define PL_SZ_PRE 4096 /* predelay, up to 32 x 90 = 2,880 samples (the plate runs at 24 kHz) */
#define PL_SZ_IN1 256 /* 115 */
#define PL_SZ_IN2 256 /* 86 */
#define PL_SZ_IN3 512 /* 306 */
#define PL_SZ_IN4 512 /* 223 */
#define PL_SZ_AP1L 1024 /* 542 + 13 */
#define PL_SZ_D1L 4096 /* 3591 */
#define PL_SZ_AP2L 2048 /* 1452 */
#define PL_SZ_D2L 4096 /* 3000 */
#define PL_SZ_AP1R 1024 /* 732 + 13 */
#define PL_SZ_D1R 4096 /* 3401 */
#define PL_SZ_AP2R 4096 /* 2142 */
#define PL_SZ_D2R 4096 /* 2551 */

#define PL_OFF_PRE 0
#define PL_OFF_IN1 (PL_OFF_PRE + PL_SZ_PRE)
#define PL_OFF_IN2 (PL_OFF_IN1 + PL_SZ_IN1)
#define PL_OFF_IN3 (PL_OFF_IN2 + PL_SZ_IN2)
#define PL_OFF_IN4 (PL_OFF_IN3 + PL_SZ_IN3)
#define PL_OFF_AP1L (PL_OFF_IN4 + PL_SZ_IN4)
#define PL_OFF_D1L (PL_OFF_AP1L + PL_SZ_AP1L)
#define PL_OFF_AP2L (PL_OFF_D1L + PL_SZ_D1L)
#define PL_OFF_D2L (PL_OFF_AP2L + PL_SZ_AP2L)
#define PL_OFF_AP1R (PL_OFF_D2L + PL_SZ_D2L)
#define PL_OFF_D1R (PL_OFF_AP1R + PL_SZ_AP1R)
#define PL_OFF_AP2R (PL_OFF_D1R + PL_SZ_D1R)
#define PL_OFF_D2R (PL_OFF_AP2R + PL_SZ_AP2R)
#define PLATE_LINES_SAMPLES (PL_OFF_D2R + PL_SZ_D2R) /* 30,208 samples = 60,416 bytes */

/* The lines whose length can change. VL_AP1L and VL_AP1R are the modulated allpasses (Q16
 * length, slewed, interpolated); the other seven have whole-sample delays that crossfade. */
enum { VL_PRE, VL_AP1L, VL_D1L, VL_AP2L, VL_D2L, VL_AP1R, VL_D1R, VL_AP2R, VL_D2R, VL_COUNT };
#define VL_IS_FRAC(i) ((i) == VL_AP1L || (i) == VL_AP1R)

typedef struct {
    int16_t *lines;             /* PLATE_LINES_SAMPLES int16, all lines */
    uint32_t t;                 /* sample counter = write index of every line */
    uint8_t snap;               /* next plate_set_knobs sets lengths directly, no slew or fade */
    uint8_t fade_blocks;        /* blocks left in the current crossfade, 0 = none */
    uint8_t next_line, next_tap; /* round-robin cursors for picking what the next fade moves */
    uint8_t xf_line[VL_COUNT];  /* 1 = this block reads the line blended from dly_old to dly */
    uint8_t xf_tap[PLATE_TAPS]; /* the same for the output taps */
    int32_t fade_f;             /* Q23 blend position at the start of this block (0 .. 32767<<8) */
    lp_t dc;                    /* input DC-blocker lowpass (dsp/common/fix.h lp1) */
    int32_t bw;                 /* input bandwidth lowpass state (Q15) */
    lp_t lp_l, lp_r;            /* tank damping lowpasses */
    int32_t len[VL_COUNT];      /* modulated allpasses: current length, Q16 samples */
    int32_t slew[VL_COUNT];     /* their per-sample change of len[] during this block, Q16 */
    int32_t dly[VL_COUNT];      /* whole-sample lines: delay in use (samples) */
    int32_t dly_old[VL_COUNT];  /* the delay a fading line is leaving */
    uint32_t lfo_l, lfo_r;      /* LFO phases, advance once per block */
    int32_t tap[PLATE_TAPS];    /* output tap delays in use, whole samples */
    int32_t tap_old[PLATE_TAPS];
    int32_t size;               /* Q15 scale of the tank lengths, 0.2 .. 1.0 */
    int32_t decay;              /* Q15 loop gain, 0.30 .. 0.85 */
    int32_t damp;               /* Q15 damping lowpass coefficient */
    int32_t dry, wet;           /* Q14: 16384 = 1.0 */
    int32_t peak;               /* largest |wet sample| of the last block, for the screen meter */
} plate_t;

/* Zero the state and attach the line block. Does not clear the lines (the caller does, in
 * whatever chunks suit it); the first plate_set_knobs after this sets lengths without slewing. */
void plate_init(plate_t *p, int16_t *lines);

/* Set the four knobs for the next block. Call once per block before plate_process. */
void plate_set_knobs(plate_t *p, int32_t blue, int32_t green, int32_t white, int32_t orange);

/* Process n (at most PLATE_BLOCK) samples: the mono input to a stereo output (Dattorro's left
 * and right tap sets, both through the dry / wet mix). outl may be the input buffer itself. */
void plate_process_stereo(plate_t *p, const int16_t *in, int16_t *outl, int16_t *outr, int n);
/* The mono form: in place, the left channel (what the OP-1 block did). */
void plate_process(plate_t *p, int16_t *buf, int n);

#endif
