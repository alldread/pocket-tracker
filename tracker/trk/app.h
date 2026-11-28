/* app.h: UI state and the app entry points, shared by trk/app.c (logic),
 * ui/screens.c (drawing) and the tests. */
#ifndef PT_APP_H
#define PT_APP_H

#include <stdint.h>
#include "song.h"
#include "seq.h"
#include "pt_hal_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Views. The map (SHIFT + direction moves between neighbours):
 *
 *            PROJECT  MIXER     GROOVE   SCENE
 *   PERFORM  SONG     CHAIN     PHRASE   INSTRUMENT   TABLE
 *
 * MIXER sits over CHAIN like the M8's. Select cycles SONG CHAIN PHRASE INSTRUMENT TABLE GROOVE
 * SCENE PROJECT MIXER. */
enum {
    PT_V_SONG = 0, PT_V_CHAIN, PT_V_PHRASE, PT_V_INSTRUMENT, PT_V_TABLE,
    PT_V_GROOVE, PT_V_SCENE, PT_V_PROJECT, PT_V_PERFORM, PT_V_MIXER, PT_V_COUNT
};

/* The pixel art pages that replace a view's normal screen (ui/screens.c). */
enum { PT_PAGE_NONE = 0, PT_PAGE_SYNTH, PT_PAGE_MIXER, PT_PAGE_DRUMS, PT_PAGE_BASS };

/* M8 key names on top of the Pocket buttons. */
enum {
    PT_K_UP = 1u << 0, PT_K_DOWN = 1u << 1, PT_K_LEFT = 1u << 2, PT_K_RIGHT = 1u << 3,
    PT_K_EDIT = 1u << 4,    /* A */
    PT_K_OPTION = 1u << 5,  /* B */
    PT_K_SHIFT = 1u << 6,   /* L1 or X */
    PT_K_PLAY = 1u << 7,    /* Start */
    PT_K_GROUP = 1u << 8,   /* R1: group mute modifier (performance) */
    PT_K_THROW = 1u << 9,   /* Y: fx throw modifier */
    PT_K_SELECT = 1u << 10  /* Select: view ring */
};
#define PT_K_DIRS (PT_K_UP | PT_K_DOWN | PT_K_LEFT | PT_K_RIGHT)

/* Phrase view columns. */
enum { PT_PC_NOTE = 0, PT_PC_VEL, PT_PC_INST, PT_PC_FX1, PT_PC_FXV1, PT_PC_FX2, PT_PC_FXV2, PT_PC_FX3, PT_PC_FXV3, PT_PC_COUNT };
/* Table view columns. */
enum { PT_TC_TSP = 0, PT_TC_VOL, PT_TC_FX1, PT_TC_FXV1, PT_TC_FX2, PT_TC_FXV2, PT_TC_FX3, PT_TC_FXV3, PT_TC_COUNT };
/* Instrument view rows. */
enum { PT_IC_NAME = 0, PT_IC_TYPE, PT_IC_PRESET, PT_IC_VOLUME, PT_IC_TRANSP, PT_IC_TIC, PT_IC_TABLE, PT_IC_MIDICH, PT_IC_PARAM0, PT_IC_COUNT = PT_IC_PARAM0 + PT_INST_PARAMS };
/* The SYNTH knob panel: the 16 params on 3 pages of 6 knobs (the last page has 4). */
#define PT_SYN_KNOBS 6
#define PT_SYN_PAGES 3
/* The DRUMS page: rows (pads, steps, knobs) and its five knobs (tune, decay, tone, level, send). */
enum { PT_DR_PADS = 0, PT_DR_STEPS, PT_DR_KNOBS };
#define PT_DRUM_KNOBS 5
/* The BASS page: three switches (wave, sub, glide) then six knobs (cutoff, reso, env mod, decay,
 * drive, level); PT_BASS_ITEMS entries of pt_bass_item_param (snd_bass.h BK_*). */
#define PT_BASS_SWITCHES 3
#define PT_BASS_ITEMS 9
/* Project view rows. */
enum { PT_PR_TEMPO = 0, PT_PR_TRANSPOSE, PT_PR_GROOVE, PT_PR_QUANT, PT_PR_NAME, PT_PR_SLOT, PT_PR_SAVE, PT_PR_LOAD, PT_PR_NEW, PT_PR_DEMO, PT_PR_KIND0, PT_PR_COUNT = PT_PR_KIND0 + PT_TRACKS };
/* Scene view columns: 0 song row, 1..8 track mutes, 9..15 fx latches. */
#define PT_SC_COLS 16

#define PT_CLIP_ROWS 64
#define PT_CLIP_COLS 16
#define PT_MSG_LEN 48

typedef struct {
    int view, prev_view;
    /* cursors */
    int song_row, track, song_scroll;
    int chain_id, chain_pos, chain_col;
    int phrase_id, phrase_row, phrase_col;
    int inst_id, inst_cursor, name_pos;
    int inst_list;                /* SYNTH, DRUM, BASS: 1 = the generic list instead of the page */
    int drum_row, drum_step, drum_knob;   /* DRUMS page cursor (PT_DR_*) */
    int drum_pad;                 /* DRUMS: a pad picked that has no instrument yet, -1 = inst_id's */
    int bass_item;                /* BASS page cursor: 0..2 switches, 3..8 knobs */
    int table_id, table_row, table_col;
    int groove_id, groove_row;
    int scene_id, scene_col, scene_scroll;
    int project_cursor, save_slot;
    int demo_pick;                /* PROJECT's DEMO row: 0 POCKET HOUSE, 1 MIX CHECK */
    int mixer_page, master_cursor;   /* MIXER: 0 the strips, 1 the master page (RIGHT past T8); its knob */
    /* selection + clipboard */
    int sel_on, sel_r0, sel_c0, sel_fresh;
    uint8_t clip[PT_CLIP_ROWS][PT_CLIP_COLS];
    int clip_rows, clip_cols, clip_view, clip_col0;
    /* last values for EDIT on an empty cell */
    uint8_t last_chain, last_phrase, last_inst, last_note, last_vel, last_fx, last_fxv;
    uint8_t last_tsp, last_groove, last_tbl_tsp, last_tbl_vol;
    /* key state (PT_K_*) */
    uint32_t held, pressed, released, prev_held;
    uint32_t edit_down_ms, last_edit_tap_ms;
    int edit_used, option_used, shift_used, play_used;
    int option_before_shift;      /* OPTION was already held when SHIFT came */
    int hold_mute_track, hold_solo_track;
    /* performance */
    int live;
    uint8_t group_mask, throws, throws_sent;
    /* misc */
    char msg[PT_MSG_LEN];
    uint32_t msg_until, ms;
    int blink;
    int dirty;
} pt_ui_t;

/* The one app instance (trk/app.c). */
pt_ui_t   *pt_app_ui(void);
pt_song_t *pt_app_song(void);
pt_seq_t  *pt_app_seq(void);

/* Feed abstract keys directly (tests and keyboard): same path as pt_app_tick. */
void pt_app_keys(uint32_t held, uint32_t ms);
void pt_app_message(const char *s);
const char *pt_view_name(int view);
/* 1 when the INSTRUMENT view shows the SYNTH knob panel instead of the parameter list. */
int pt_inst_panel(const pt_ui_t *ui, const pt_song_t *s);
/* Which pixel art page is on screen (PT_PAGE_*), PT_PAGE_NONE for the normal views. */
int pt_page(const pt_ui_t *ui, const pt_song_t *s);
/* DRUMS: the pad a drum instrument plays (its slot mod 9, as pt_snd_note_on), the used DRUM
 * instrument that plays a pad (-1: none yet), the pad on screen, and which steps of a phrase hit
 * the pad (out[step]: 0 nothing, 1 this pad, 2 another note). The knobs' parameter slots. */
int pt_drum_pad_of(int inst);
int pt_drum_inst_for_pad(const pt_song_t *s, int pad);
int pt_drum_shown_pad(const pt_ui_t *ui, const pt_song_t *s);
void pt_drum_steps(const pt_song_t *s, int phrase, int pad, uint8_t out[PT_STEPS]);
/* The kit (the DRUMS page over the song row and chain position in ui): the phrase a track plays
 * there (-1 none), the DRUM track that holds a pad there (-1 none), and which steps hit the pad on
 * any drum track (1), or hold another note on the pad's own track (2). */
int  pt_kit_phrase(const pt_song_t *s, const pt_ui_t *ui, int track);
int  pt_kit_home(const pt_song_t *s, const pt_ui_t *ui, int pad);
void pt_drum_kit_steps(const pt_song_t *s, const pt_ui_t *ui, int pad, uint8_t out[PT_STEPS]);
extern const uint8_t pt_drum_knob_param[PT_DRUM_KNOBS];
extern const uint8_t pt_bass_item_param[PT_BASS_ITEMS];

#ifdef __cplusplus
}
#endif
#endif /* PT_APP_H */
