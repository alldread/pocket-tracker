/*
 * wavetable: a wavetable synth voice in fixed point, first written for a Blackfin DSP target.
 *
 * What the original target gave a synth voice: render(this, out[128],
 * params[8]) is called once per 64-sample effect block for every voice whose gate is on, and must
 * write 128 int16 samples at 88.2 kHz (the engine sums the voices with the amplitude envelope and
 * decimates 2:1 to 44.1 kHz before the effect). The pitch arrives as a 32-bit phase increment per
 * sample at 0xFF801950 (one cycle = 2^32, block-constant, portamento and pitch LFO already in it),
 * the knobs as params[0..3] = blue, green, white, orange (0..32767, LFO modulation already applied).
 *
 * The sound: one table = WT_FRAMES single-cycle frames of WT_FRAME_N samples; a frame position
 * between two frames is a linear morph; a sample position within the frame is linearly interpolated;
 * and each table is stored WT_LEVELS times with fewer harmonics each time ("mips"), the level chosen
 * from the pitch so the top partial stays under 30 kHz at the 88.2 kHz render rate (the engine's
 * decimator removes the rest). Tables are baked into the firmware block tools/gen_wavetables.py writes
 * (format in that script; wt_header_t / wt_dir_t below).
 *
 * Knobs:
 *   blue   table:   the knob's travel is split evenly over the tables in the block.
 *   green  morph:   frame position 0 .. WT_FRAMES - 1, continuous (put the LFO on green).
 *   white  unison:  0 = one oscillator; above that a second oscillator detuned up to 40 cents (the
 *                   two sit symmetrically around the note), faded in over the first 2048 of the knob.
 *   orange tone:    a one-pole lowpass 150 Hz .. 18 kHz in 32 steps; the top step is a bypass.
 *
 * Cost: per sample per oscillator about 14 Blackfin instructions (phase add, index, two reads,
 * two fractional multiplies), the tone filter 7, the unison mix 6; the morph (257 samples) runs
 * once per block per distinct (table, level, green) and is cached across voices and blocks.
 *
 * Fixed point: samples Q15 int16; phases uint32 (Q32 cycles); weights Q15; no floats.
 */
#ifndef WAVETABLE_H
#define WAVETABLE_H

#include <stdint.h>

#include "fix.h"
#include "wt_tables.h"

#define WT_BLOCK 64           /* samples per render call: Pocket Tracker renders at 48 kHz with no oversampling, so one tracker block */
#define WT_VOICES 4           /* Pocket Tracker: four CPU voices to fit the 2,000 cycle budget (12 on the groovebox, 6 on the OP-1) */
#define WT_LEVEL_Q15 11469    /* 0.35: output level per voice, so six voices and the envelope sum like a stock engine */
#define WT_UNISON_FADE 2048   /* white 0 .. 2048 fades the second oscillator in */
#define WT_KEY_NONE 0u            /* an empty morph slot: real keys have bit 31 set, so zeroed memory is empty */

/* The block header and directory entry, exactly as tools/gen_wavetables.py writes them (little-endian). */
typedef struct {
    uint32_t magic0, magic1;  /* "OP1W", "T001" */
    uint32_t n_tables, frames, levels, frame_len, data_bytes, fs;
} wt_header_t;

typedef struct {
    char name[16];
    uint32_t offset;          /* bytes from the block start to level 0, frame 0 */
    uint32_t reserved[3];
} wt_dir_t;

typedef struct {
    uint32_t phase[2];        /* the two oscillators' Q32 phases */
    lp_t tone;                /* one-pole state */
    int32_t level;            /* mip level used by the last render (for the tests) */
    int32_t table;            /* table index used by the last render */
    const int16_t *frame;     /* the morphed frame the last render played (valid until the next render of any voice) */
    uint32_t shape_key;       /* (table << 15) | green of that frame: what the screen shows */
    int16_t gain_a, gain_b;   /* the two oscillators' Q15 gains in the last render (32767 / 0 without unison) */
    int16_t tone_c;           /* the tone coefficient of the last render (32767 = bypass) */
} wt_voice_t;

typedef struct {
    uint32_t key;             /* 0x80000000 | (table << 24) | (level << 16) | green, or WT_KEY_NONE */
    int16_t buf[WT_FRAME_LEN];
} wt_morph_t;

typedef struct {
    const uint8_t *blk;       /* the table block, or 0 */
    uint32_t n_tables, frames, levels;
    uint8_t valid;            /* 1 when the block passed its checks; otherwise every render is silence */
    uint8_t morph_next;       /* round-robin replacement in the morph cache */
    uint32_t morph_hits, morph_misses;
    wt_voice_t voice[WT_VOICES];
    wt_morph_t morph[WT_VOICES];
} wt_engine_t;

/* Attach the table block (checks its header; e->valid says whether it can be played) and zero the voices. */
void wt_init(wt_engine_t *e, const void *block);

/* Only the block part of wt_init: reads the header into e (valid last) and leaves the voices, the morph
 * cache and the counters alone. Idempotent, so a wrapper can call it from the audio thread and
 * the UI thread on zeroed memory without one undoing the other (zeroed voices and an all-zero cache are
 * a valid start). */
void wt_attach(wt_engine_t *e, const void *block);

/* A new note on voice v: phases and the tone filter start from zero. */
void wt_note_on_voice(wt_engine_t *e, int v);

/* Render n (<= WT_BLOCK) samples of voice v into out, with the per-sample increments inc[n] and the
 * knobs params[0..3]. Silence if the block is not valid. (Pocket Tracker: n added, the sequencer splits
 * blocks at tick boundaries.) */
void wt_render_voice(wt_engine_t *e, int v, const int32_t *inc, const int16_t *params, int16_t *out, int n);

/* The two oscillators' Q15 gains for a white knob value (0..32767): without unison 1.0 / 0, then the
 * second fades in over WT_UNISON_FADE to an equal split; the sum is always 1.0. */
static inline void wt_unison_gains(int32_t white, int16_t *ga, int16_t *gb)
{
    int32_t g2 = white * (32767 / WT_UNISON_FADE);
    if (g2 > 32767)
        g2 = 32767;
    *gb = (int16_t)(g2 >> 1);         /* 0 .. 0.5 */
    *ga = (int16_t)(32767 - *gb);     /* 1.0 .. 0.5 */
}

/* Which mip level a Q32 increment at WT_FS selects (0 .. levels - 1). */
int wt_level_for_inc(const wt_engine_t *e, uint32_t inc);

/* The level-0 (full) frame for (table, green) morphed into dst[WT_FRAME_LEN], at the same level as the
 * frames the voices play, without touching the morph cache (for the screen, from any thread). Zeros if
 * the block is not valid. */
void wt_shape(const wt_engine_t *e, uint32_t table, int32_t green, int16_t *dst);

#endif
