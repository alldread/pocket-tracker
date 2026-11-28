/* song.h: the Pocket Tracker data model, shaped after the Dirtywave M8.
 *
 *   song   -> 256 rows x 8 tracks of chain ids (FF = empty)
 *   chain  -> 16 steps of (phrase id, transpose)
 *   phrase -> 16 steps of (note, velocity, instrument, 3 x FX + value)
 *   table  -> 16 rows of (transpose, volume, 3 x FX + value); table i < 128
 *             belongs to instrument i, 128..255 are free (TBL / TBX)
 *   groove -> up to 16 tick counts per step (6 = straight 16ths, 00 skips,
 *             FF = end / loop)
 *   instrument -> an engine kind (track_kinds.h) + 16 parameter bytes
 *   scene  -> Ryan's layer: a song row plus a mute mask, latched fx and a
 *             name, cued as a whole (32 of them)
 *
 * Plain C99, fixed size arrays, no malloc. The save format is a versioned
 * little endian byte stream (pt_song_save) of about 86 KB; a 256 KB slot
 * holds one song. */
#ifndef PT_SONG_H
#define PT_SONG_H

#include <stdint.h>
#include "track_kinds.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PT_TRACKS        8
#define PT_SONG_ROWS     256
#define PT_CHAINS        255     /* ids 00..FE, FF is empty */
#define PT_CHAIN_LEN     16
#define PT_PHRASES       255
#define PT_STEPS         16
#define PT_FX_COLS       3
#define PT_INSTRUMENTS   128
#define PT_INST_PARAMS   16
#define PT_TABLES        256
#define PT_TABLE_ROWS    16
#define PT_GROOVES       32
#define PT_GROOVE_LEN    16
#define PT_SCENES        32
#define PT_NAME_LEN      12
#define PT_SONG_NAME_LEN 16

#define PT_BPM_MIN       40
#define PT_BPM_MAX       300
#define PT_TICKS_PER_BEAT 24    /* 24 ppq, like MIDI clock and the M8 */
#define PT_TICKS_PER_STEP 6     /* a straight 16th */
#define PT_TICKS_PER_BAR  96    /* 16 steps x 6 ticks: the switch grid */

/* Cell sentinels. */
#define PT_NONE          0xFF   /* empty cell (chain, phrase, inst, vel, ...) */
#define PT_NOTE_NONE     0x00   /* no note on this step */
#define PT_NOTE_OFF      0xFF   /* note off */
#define PT_NOTE_FROM_MIDI(m) ((uint8_t)((m) + 1))   /* 1..128 */
#define PT_NOTE_TO_MIDI(n)   ((int)(n) - 1)
#define PT_NOTE_IS_PITCH(n)  ((n) >= 1 && (n) <= 128)
#define PT_VEL_DEFAULT   0x64

/* Live cue quantize (project setting, like the M8's LIVE QUANTIZE). */
enum { PT_QUANT_CHAIN_END = 0, PT_QUANT_BAR = 1, PT_QUANT_NOW = 2 };

/* FX command ids. Names follow the M8 appendix; see docs/TRACKER.md for the
 * implemented set and the semantics. 0x40..0x4F are the instrument's 16
 * parameter slots (shown by the parameter's own 3 letter label, absolute). */
enum {
    PT_FX_NONE = 0,
    /* sequencer */
    PT_FX_ARP, PT_FX_ARC, PT_FX_CHA, PT_FX_DEL, PT_FX_GRV, PT_FX_GGR,
    PT_FX_HOP, PT_FX_INS, PT_FX_KIL, PT_FX_OFF, PT_FX_RET, PT_FX_REP,
    PT_FX_RTO, PT_FX_RND, PT_FX_PSL, PT_FX_PBN, PT_FX_PVB, PT_FX_PVX,
    PT_FX_SNG, PT_FX_NTH, PT_FX_TBL, PT_FX_THO, PT_FX_TIC, PT_FX_TBX,
    PT_FX_TPO, PT_FX_TSP,
    /* instrument (relative offsets) */
    PT_FX_VOL, PT_FX_PIT, PT_FX_FIN,
    /* mixer */
    PT_FX_VT1, PT_FX_VT2, PT_FX_VT3, PT_FX_VT4,
    PT_FX_VT5, PT_FX_VT6, PT_FX_VT7, PT_FX_VT8,
    /* named but not implemented yet (accepted, ignored) */
    PT_FX_RNL, PT_FX_RMX, PT_FX_SCA, PT_FX_SCG, PT_FX_SED, PT_FX_NXT,
    PT_FX_VMV, PT_FX_EQM, PT_FX_EQI,
    PT_FX_COUNT_BASE,
    PT_FX_PARAM0 = 0x40,
    PT_FX_PARAM15 = 0x4F
};

typedef struct {
    uint8_t note;     /* PT_NOTE_NONE, MIDI+1, or PT_NOTE_OFF */
    uint8_t vel;      /* 00..7F or PT_NONE (keep) */
    uint8_t inst;     /* instrument id or PT_NONE (no retrigger of the patch) */
    uint8_t fx[PT_FX_COLS];
    uint8_t fxv[PT_FX_COLS];
} pt_step_t;

typedef struct { pt_step_t step[PT_STEPS]; } pt_phrase_t;

typedef struct {
    uint8_t phrase[PT_CHAIN_LEN];     /* phrase id or PT_NONE (end) */
    int8_t  transpose[PT_CHAIN_LEN];  /* semitones */
} pt_chain_t;

typedef struct {
    uint8_t transpose;   /* PT_NONE = no change, else int8 semitones + 0x80 */
    uint8_t vol;         /* PT_NONE = keep, else multiplier 00..FF (FF = 1.0) */
    uint8_t fx[PT_FX_COLS];
    uint8_t fxv[PT_FX_COLS];
} pt_table_row_t;

typedef struct { pt_table_row_t row[PT_TABLE_ROWS]; } pt_table_t;

typedef struct { uint8_t ticks[PT_GROOVE_LEN]; } pt_groove_t; /* PT_NONE = end */

typedef struct {
    char    name[PT_NAME_LEN];
    uint8_t kind;        /* PT_KIND_* */
    uint8_t preset;      /* engine preset / sample slot */
    uint8_t midi_ch;     /* 0..15 (MIDI OUT) */
    uint8_t volume;      /* 00..7F default output level */
    uint8_t transp;      /* 1: follow chain / song transpose, 0: ignore (drums) */
    uint8_t table_tic;   /* default table tick rate, 01 = every tick */
    uint8_t table;       /* table id, defaults to own index */
    uint8_t used;        /* 0 = "NONE" slot */
    uint8_t param[PT_INST_PARAMS];
} pt_instrument_t;

typedef struct {
    char    name[PT_NAME_LEN];
    uint8_t song_row;    /* which song row this scene cues */
    uint8_t mute_mask;   /* bit t: track t muted when the scene lands */
    uint8_t fx_latch;    /* bit i: throw i latched on */
    uint8_t used;
} pt_scene_t;

typedef struct {
    char     name[PT_SONG_NAME_LEN];
    uint16_t bpm;             /* 40..300 */
    int8_t   transpose;       /* global semitones */
    uint8_t  groove;          /* default groove */
    uint8_t  live_quantize;   /* PT_QUANT_* */
    uint8_t  track_kind[PT_TRACKS];  /* mute group of each track */
    uint8_t  track_vol[PT_TRACKS];   /* MIXER fader per track, E0 = unity (PT_PARAM_TRACK_VOL) */
    uint8_t  master[PT_MASTER_KNOBS]; /* the master knobs (PT_MK_*), knob x 255; the MIXER's master page */
    uint8_t  song[PT_SONG_ROWS][PT_TRACKS];
    pt_chain_t      chain[PT_CHAINS];
    pt_phrase_t     phrase[PT_PHRASES];
    pt_table_t      table[PT_TABLES];
    pt_groove_t     groove_list[PT_GROOVES];
    pt_instrument_t inst[PT_INSTRUMENTS];
    pt_scene_t      scene[PT_SCENES];
} pt_song_t;

#define PT_SONG_FORMAT_VERSION 4   /* 3 added the mixer's track_vol, 4 the master knobs; 2 and 3 still load */
#define PT_TRACK_VOL_UNITY 0xE0
#define PT_SONG_MAGIC 0x4B525450u /* "PTRK" little endian */
#define PT_SONG_SAVE_MAX (96 * 1024)

void pt_song_init(pt_song_t *s);   /* blank song, 120 BPM, groove 00 = 06 06 */
void pt_song_demo(pt_song_t *s);   /* POCKET HOUSE: the built in demo for screens and tests */
void pt_song_mixcheck(pt_song_t *s); /* MIX CHECK: the demo's sounds one at a time, then layered */

int  pt_song_save(const pt_song_t *s, uint8_t *buf, int cap); /* bytes or <0 */
int  pt_song_load(pt_song_t *s, const uint8_t *buf, int len); /* 0 or <0 */
int  pt_song_save_slot(const pt_song_t *s, int slot);
int  pt_song_load_slot(pt_song_t *s, int slot);

/* "Is it used anywhere" helpers for the * marker and double tap EDIT. */
int  pt_song_chain_used(const pt_song_t *s, int chain);
int  pt_song_phrase_used(const pt_song_t *s, int phrase);
int  pt_song_chain_empty(const pt_song_t *s, int chain);   /* no phrases */
int  pt_song_phrase_empty(const pt_song_t *s, int phrase); /* no notes/fx */
int  pt_song_find_free_chain(const pt_song_t *s);  /* -1 if none */
int  pt_song_find_free_phrase(const pt_song_t *s);
int  pt_song_find_free_inst(const pt_song_t *s);
int  pt_song_find_free_table(const pt_song_t *s);  /* 128..255 */
/* Row where a track's contiguous chain block starts (for the loop back). */
int  pt_song_block_start(const pt_song_t *s, int track, int row);

/* Helpers shared by the sequencer and the screens. */
uint32_t pt_crc32(const uint8_t *p, int n);
void pt_note_name(uint8_t note, char out[4]);        /* "C-4" "A#3" "OFF" "---" */
void pt_fx_name(uint8_t fx, int kind, char out[4]);  /* "ARP", "CUT", "---" */
const char *pt_fx_help(uint8_t fx);                  /* one line, for the footer */
int  pt_fx_implemented(uint8_t fx);
uint8_t pt_fx_step(uint8_t fx, int dir);             /* next/prev command id */
const char *pt_kind_name(int kind);                  /* "DRUM" "BASS" ... */
const char *pt_kind_short(int kind);                 /* "DRM" "BAS" ... */
const char *pt_param_name(int kind, int p);          /* 3 letters */
/* The engine's stock value of parameter p as a byte (what snd/ starts an instrument at), so the
 * song shows what plays. DRUM and BASS have real tables (snd_drums.c, snd_bass.c); others 0x80.
 * A DRUM's pad is its slot number mod 9, which picks the drum's stock level, pan and send. */
uint8_t pt_inst_param_default(int kind, int inst, int p);
/* Load those stock bytes into an instrument (the demo, and a TYPE change to DRUM or BASS). */
void pt_inst_load_defaults(pt_instrument_t *in, int inst);
/* The nine drum pads, as pt_snd_note_on plays them: pad = instrument slot mod 9. */
#define PT_DRUM_PADS 9
const char *pt_drum_pad_name(int pad);               /* "KICK" .. "CRASH" */
int pt_drum_pad_note(int pad);                        /* the General MIDI note a hit writes */
void pt_hex2(uint8_t v, char out[3]);
void pt_hex3(int v, char out[4]);

#ifdef __cplusplus
}
#endif
#endif /* PT_SONG_H */
