/*
 * chorus: a Juno-style chorus in fixed point, first written for a Blackfin DSP target.
 *
 * The Roland Juno-6/60/106 chorus is two bucket-brigade delay lines, one per output channel, each
 * swept between about 1.5 and 5.4 ms by one triangle LFO, the two in opposite phase, each mixed
 * with the dry signal. The OP-1's synth and drum effect slots are mono, so this is the mono sum of
 * that: dry + (line A + line B) / 2, A and B swept in opposite phase, which is what a mono recording
 * of a Juno chorus is. Both lines delay the same input, so one ring holds them: it is written once
 * per block and read at two moving positions with linear interpolation.
 *
 * Measurements this starts from (design notes; tools/gen_chorus_tables.py turns them into
 * dsp/chorus/chorus_tables.h):
 *   I     0.513 Hz, 1.66 .. 5.35 ms
 *   II    0.863 Hz, 1.54 .. 5.15 ms
 *   I+II  9.75 Hz,  3.22 .. 3.68 ms (a fast, narrow wobble)
 *
 * Knobs (the OP-1 passes int16 0..32767; the Phone page we borrow scales all four over that range
 * in its own code, docs/firmware-map.md 13.):
 *   blue   mode:  bottom third I, middle third II, top third I+II. The middle half of each third
 *                 is the mode exactly; between them the rate, centre and sweep glide from one mode
 *                 to the next, so blue is also a free rate control.
 *   green  depth: scales the mode's sweep: 0 = no sweep (both lines sit at the centre delay, a
 *                 static doubling), middle = the Juno's own sweep, top = twice it (clamped so the
 *                 shortest delay stays above CHORUS_MIN_DELAY).
 *   white  tone:  the BBD path's band limit, two one-poles in cascade, 4 kHz (bottom) .. 16 kHz
 *                 (top), 32 steps.
 *   orange mix:   0 = dry only (exact), middle = dry and wet at half each (the Juno's 50/50), top =
 *                 wet only. A linear crossfade: the sum of the two gains is always 1.0, so the mix
 *                 never clips on its own.
 *
 * No clicks: the LFO itself moves the delays by at most 0.9% of a sample per sample; a knob change
 * moves them toward their new values at no more than CHORUS_SLEW_MAX per sample (a 3% pitch bend
 * for a few tens of milliseconds), and the LFO phase is continuous through a rate change.
 *
 * Fixed point: samples Q15 int16; delays in Q16 samples (Q8 in the tables); gains Q14 (16384 =
 * 1.0) for the mix, Q15 for the tone filter. No floats.
 */
#ifndef CHORUS_H
#define CHORUS_H

#include <stdint.h>

#include "fix.h"

#define CHORUS_BLOCK 64                  /* samples per chorus_process call (the engine's block, map 2.) */
#define CHORUS_RING 512                  /* ring size in samples, a power of two */
#define CHORUS_RING_MASK (CHORUS_RING - 1)
/* The caller supplies CHORUS_RING_SAMPLES int16: one extra entry after the ring that always
 * mirrors entry 0, so the interpolation's second read (index + 1) never needs the wrap mask. */
#define CHORUS_RING_SAMPLES (CHORUS_RING + 1)
/* A block is written before it is read, so at the first sample of a block the ring still holds
 * CHORUS_RING - CHORUS_BLOCK = 448 older samples: the longest delay must stay below that. */
#define CHORUS_MIN_DELAY_Q8 (4 * 256)    /* 4 samples: the interpolation never reads ahead of the write */
#define CHORUS_MAX_DELAY_Q8 (440 * 256)  /* 10 ms; the deepest sweep of mode I at twice the Juno's depth is 318 */
#define CHORUS_SLEW_MAX 2048             /* Q16 samples per sample = 1/32: how fast a delay may chase a knob */

typedef struct {
    int16_t *ring;          /* CHORUS_RING_SAMPLES int16 */
    uint32_t t;             /* sample counter = ring write index */
    uint8_t snap;           /* next chorus_set_knobs sets the delays directly, no slew */
    int32_t cur[2];         /* delay of line A, B at the start of this block, Q16 samples */
    int32_t slew[2];        /* their change per sample during this block, Q16 */
    uint32_t lfo;           /* triangle LFO phase, advances once per block */
    int32_t tone;           /* Q15 one-pole coefficient (both poles) */
    int32_t dry, wet;       /* Q14 mix gains, dry + wet = 16384 */
    int32_t lp1, lp2;       /* tone filter states, Q15 */
    int32_t lp3, lp4;       /* tone filter states of line B in the stereo variant (groovebox) */
    int32_t peak;           /* largest |wet sample| of the last block, for the screen meter */
    int16_t lfo_pos[2];     /* where each line is in its sweep, 0..32767, for the screen */
    int16_t mode_ind;       /* 0 = I, 16384 = II, 32767 = I+II (the nearer one while gliding) */
    uint32_t inc;           /* what the knobs resolved to this block (read by the tests) */
    int32_t centre_q8, exc_q8;
} chorus_t;

/* Zero the state and attach the ring. Does not clear the ring (the caller does); the first
 * chorus_set_knobs after this sets the delays without slewing. */
void chorus_init(chorus_t *c, int16_t *ring);

/* Set the four knobs for the next block. Call once per block before chorus_process. */
void chorus_set_knobs(chorus_t *c, int32_t blue, int32_t green, int32_t white, int32_t orange);

/* Process n (at most CHORUS_BLOCK) samples in place. */
void chorus_process(chorus_t *c, int16_t *buf, int n);
/* Groovebox addition: the true Juno, line A to one channel and line B to the other, each through
 * its own tone filter, wet only (the caller mixes). in is mono, n at most CHORUS_BLOCK. */
void chorus_process_stereo(chorus_t *c, const int16_t *in, int16_t *outa, int16_t *outb, int n);

#endif
