/* seq.h: the sample accurate sequencer, M8 model.
 *
 * Time: 24 ticks per quarter note (PT_TICKS_PER_BEAT). A phrase step eats
 * the number of ticks its groove says (06 = a straight 16th). The tick
 * clock is derived from pt_app_render's sample stream: pt_seq_slice() cuts
 * every audio block at tick boundaries and fires the tick there, so every
 * event lands on the exact sample. With an external MIDI clock each 24 ppq
 * pulse IS a tick (pt_seq_ext_clock).
 *
 * Each of the 8 tracks has its own play position (song row, chain step,
 * phrase row, groove) like the M8. Live cues (a track chain or a whole song
 * row / scene) wait for the LIVE QUANTIZE point: chain end, next bar
 * (96 ticks), or now (next step).
 *
 * Threading: the UI pushes commands into a small ring (one producer, the
 * 60 Hz tick; one consumer, the audio context). State the UI reads is
 * written only by the audio side. No locks, no malloc. */
#ifndef PT_SEQ_H
#define PT_SEQ_H

#include <stdint.h>
#include "song.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { PT_LOOP_SONG = 0, PT_LOOP_CHAIN = 1, PT_LOOP_PHRASE = 2 };

typedef struct {
    uint8_t id, row, tic, ctr, on, hop_left, hop_row, started, wait;
} pt_tbl_run_t;

typedef struct {
    /* position */
    uint8_t active;        /* playing a phrase */
    uint8_t song_row, chain, step, phrase, row;
    int8_t  transpose;     /* chain transpose */
    uint8_t loop_count;    /* phrase loops (NTH) */
    uint8_t groove, gpos;
    uint8_t ticks_left;    /* ticks until the next step starts */
    uint8_t row_tick;      /* tick index inside the current step */
    uint8_t loop_mode;     /* PT_LOOP_* */
    /* live cue */
    int16_t cue_row;       /* song row cued or -1 */
    uint8_t cue_quant;
    /* voice */
    uint8_t inst;          /* instrument id or PT_NONE */
    uint8_t note;          /* MIDI sounding or PT_NONE */
    uint8_t vel;           /* step velocity 00..7F */
    int8_t  vol_off;       /* VOL (relative) */
    int16_t pitch_fx;      /* PIT/FIN/PBN, 1/256 semitone */
    int16_t arp_off, vib_off, porta_cur, porta_target, porta_step;
    uint8_t porta_ticks;
    int8_t  tbl_tsp;       /* table transpose */
    uint8_t tbl_vol;       /* table volume multiplier, FF = 1.0 */
    int16_t pitch_sent;
    int16_t vol_sent;
    /* step fx runtime */
    uint8_t delay, kill, off;
    uint8_t ret_ticks, ret_vol, ret_single;
    uint8_t arp_on, arp_x, arp_y, arp_speed, arp_mode, arp_idx, arp_ctr;
    int16_t pbn;
    uint8_t vib_on, vib_speed, vib_depth, vib_phase;
    uint8_t rep_on, rep_fx, rep_val, rep_col, rep_armed; int8_t rep_inc; uint8_t rto_on, rto;
    uint8_t hop_pending, hop_row, stop_pending;
    int8_t  sng_pending; uint8_t sng_on;
    pt_tbl_run_t tbl, aux;
    /* mutes */
    uint8_t mute, solo;    /* latched by the UI */
    uint8_t muted_eff;     /* what the audio side applied */
} pt_seq_track_t;

/* UI -> audio command ring. */
enum {
    PT_CMD_PLAY_SONG = 1, PT_CMD_PLAY_CHAIN, PT_CMD_PLAY_PHRASE, PT_CMD_STOP,
    PT_CMD_CUE_TRACK, PT_CMD_CUE_ROW, PT_CMD_CUE_SCENE, PT_CMD_MUTE, PT_CMD_SOLO,
    PT_CMD_CLEAR_MUTES, PT_CMD_GROUP_MASK, PT_CMD_BPM, PT_CMD_NOTE_PREVIEW,
    PT_CMD_NOTE_PREVIEW_OFF
};
typedef struct { uint8_t op; int16_t a, b, c; } pt_cmd_t;
#define PT_CMD_RING 32

typedef struct {
    pt_song_t *song;
    /* ---- command ring (UI writes wr, audio writes rd) ---- */
    pt_cmd_t cmd[PT_CMD_RING];
    volatile uint32_t cmd_wr, cmd_rd;
    /* ---- state (audio writes, UI reads) ---- */
    volatile int playing;
    volatile int live;             /* live mode flag (UI owned, mirrored) */
    volatile uint32_t tick_count;  /* ticks since play started */
    volatile uint32_t sample_pos;  /* samples since init */
    volatile int cue_row_all;      /* a whole row cue pending or -1 */
    volatile int cue_scene;        /* scene pending or -1 */
    volatile uint8_t group_mute;   /* bit per PT_KIND_* (performance) */
    volatile uint8_t scene_mute;   /* bit per track from the last scene */
    volatile uint8_t fx_latch;     /* throws latched by the last scene */
    volatile uint8_t fx_latch_dirty;
    uint16_t bpm;
    uint32_t tick_len_fp;          /* 16.16 samples per tick */
    uint32_t acc_fp;
    uint32_t samples_to_tick;
    uint32_t rng;
    pt_seq_track_t t[PT_TRACKS];
    /* ---- external clock ---- */
    volatile int ext_follow;
    volatile uint32_t ext_pulses, ext_last_us, ext_period_us;
    uint32_t ext_seen;
} pt_seq_t;

/* The screen shows what is being heard, not what was just rendered: the audio runs a buffer
 * ahead (up to ~85 ms on the Pocket), and the render position advances in clumps when the buffer
 * refills. Every tick records the tracks' positions; pt_seq_view() rewinds a copy of the
 * sequencer to the tick that was playing `delay` samples ago (cues, mutes and solos stay live). */
void pt_seq_view(const pt_seq_t *live, uint32_t delay, pt_seq_t *out);

void pt_seq_init(pt_seq_t *s, pt_song_t *song);
void pt_seq_set_global(pt_seq_t *s);   /* which instance the ext hooks drive */

/* ---- UI side (60 Hz) ---- */
void pt_seq_play_song(pt_seq_t *s, int row);              /* all tracks from row */
void pt_seq_play_chain(pt_seq_t *s, int track, int chain);/* loop one chain, that track only */
void pt_seq_play_phrase(pt_seq_t *s, int track, int phrase);
void pt_seq_stop(pt_seq_t *s);
void pt_seq_cue_track(pt_seq_t *s, int track, int row);   /* live: chain at song[row][track] */
void pt_seq_cue_row(pt_seq_t *s, int row);                /* live: whole row */
void pt_seq_cue_scene(pt_seq_t *s, int scene);            /* row + mutes + latched fx */
void pt_seq_set_mute(pt_seq_t *s, int track, int on);
void pt_seq_set_solo(pt_seq_t *s, int track, int on);
void pt_seq_clear_mutes(pt_seq_t *s);
void pt_seq_set_group_mask(pt_seq_t *s, uint8_t mask);
void pt_seq_set_bpm(pt_seq_t *s, int bpm);
void pt_seq_preview(pt_seq_t *s, int track, int inst, int note, int vel); /* audition */
void pt_seq_preview_off(pt_seq_t *s, int track);
void pt_seq_set_ext_follow(pt_seq_t *s, int on);

/* ---- audio side ---- */
/* Frames (1..max) to render before the next tick; fires due ticks first. */
int  pt_seq_slice(pt_seq_t *s, int max);
void pt_seq_advance(pt_seq_t *s, int frames);   /* run time, no audio (tests) */

/* ---- external clock, any context ---- */
void pt_seq_ext_clock(uint32_t us);
void pt_seq_ext_start(void);
void pt_seq_ext_stop(void);

/* ---- readers ---- */
uint32_t pt_seq_bar(const pt_seq_t *s);      /* 0 based bars since play */
int  pt_seq_beat(const pt_seq_t *s);         /* 0..3 */
int  pt_seq_track_muted(const pt_seq_t *s, int track);
int  pt_seq_any_solo(const pt_seq_t *s);
uint32_t pt_seq_samples_per_tick(const pt_seq_t *s);

#ifdef __cplusplus
}
#endif
#endif /* PT_SEQ_H */
