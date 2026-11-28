/*
 * snd_drums.h: nine synthesized drum voices in the 808/909 spirit (kick, snare, clap, closed hat,
 * open hat, tom, rim, perc, crash). Ported from keeb-groovebox src/drums.c (SOURCE.txt).
 *
 * Every pad is its own instrument with six knobs (0..1, 0.5 = stock): tune (+-1 octave), decay
 * (x0.3 .. x3), tone, level, pan, send (to the plate). Float, 48 kHz, up to BLOCK frames a call.
 */
#ifndef PT_SND_DRUMS_H
#define PT_SND_DRUMS_H

#include "snd_common.h"

#define N_PADS 9
enum { PD_KICK, PD_SNARE, PD_CLAP, PD_HAT, PD_OPEN, PD_TOM, PD_RIM, PD_PERC, PD_CRASH };
#define DRUM_PARAMS 6
enum { DK_TUNE, DK_DECAY, DK_TONE, DK_LEVEL, DK_PAN, DK_SEND };

/* A pad's synthesis state: what a hit starts from, and what its memory saves at the point it
 * has been filled to. The filter coefficients come along; a hit sets them from the knobs, so
 * they are the same for every hit of one knob generation. */
typedef struct {
    float env, penv, cenv;     /* amplitude, pitch and click envelopes */
    float ph[6];               /* oscillator phases */
    int burst;                 /* clap bursts left */
    int burst_t;
    hp1_t hp, hp2;
    svf_t bp;
    uint32_t rng;
    uint32_t end_at;           /* where the hit ends, once its envelope has crossed (0 before) */
} drum_run_t;

typedef struct {
    float knob[DRUM_PARAMS];
    /* runtime */
    int active;
    drum_run_t st;
    float env_c, penv_c, cenv_c;
    float vel;
    float peak;                /* this pad's output peak in the last block (the mixer meters) */
    float tr;                  /* the tune knob as a ratio, made when the knob moves (a powf) */
    float pan_off;             /* this hit's pan offset (the closed hat alternates sides) */
    int flip;
    /* the hit's place (2026-10-21): samples since the hit, the knob generation it started with,
     * whether st is the synthesis state at pos (0 while the hit reads the pad's memory), and the
     * choke: an output fade the closed hat starts on the open one */
    uint32_t pos, gen;
    int live_ok, choked;
    float fade, fade_c;
    float hit_tone, hit_tr;    /* TONE and TUNE as the hit started: a hit is one sound, played back or not */
} drum_t;

/* A pad's memory (2026-10-21). Every hit of a pad is the same sound until TUNE, DECAY or TONE
 * moves (the noise seed, the phases, the envelopes and the filters all start over at a hit;
 * velocity, LEVEL, PAN and SEND are gains applied after), so the samples a hit synthesizes are
 * kept, before level, and the next hit plays them back: about 13 instructions a sample instead
 * of 50 to 100 with float chains the in order FPU waits on (the drums were 28% of the Pocket's
 * CPU in the drop). The memory fills as hits play; past its end a hit takes the saved state and
 * synthesizes on, extending it. len is how far it is filled, full that the hit ended inside it. */
typedef struct {
    float *buf;
    uint32_t cap, len, gen;
    int full;
    drum_run_t snap;           /* the synthesis state at len */
} drum_mem_t;

/* Floats of memory for all nine pads, each sized for its longest DECAY (about 10.6 s in all at
 * 48 kHz): the caller owns the pool, like the plate's lines. */
#define DRUM_MEM_SAMPLES (512u * 1024u)

typedef struct {
    drum_t d[N_PADS];
    drum_mem_t mem[N_PADS];
    uint32_t kgen[N_PADS];     /* bumped when TUNE, DECAY or TONE moves */
    int mem_on;
    float bus_peak;
} drums_t;

extern const char *drum_names[N_PADS];
extern const char *drum_param_names[DRUM_PARAMS];

/* mem: DRUM_MEM_SAMPLES floats for the pads' memory, or 0 to synthesize every hit */
void drums_init(drums_t *k, float *mem);
/* 0: every hit synthesizes and the memory is left alone (A/B renders, tests) */
void drums_mem_enable(drums_t *k, int on);
float drums_default(int pad, int param);
void drums_set(drums_t *k, int pad, int param, float v);
void drums_hit(drums_t *k, int pad, float vel);
/* Render n (<= BLOCK) frames, added into l / r and the mono reverb send. */
void drums_render(drums_t *k, float *__restrict l, float *__restrict r, float *__restrict send, int n);
int drums_active(const drums_t *k);

#endif
