/* trk_perf_test.c: the key scheme end to end: view navigation, editing
 * shortcuts (EDIT nudge, double tap, cut, selection, copy, paste, clone),
 * mutes with the hold / latch rule, live mode cues, performance mode
 * (groups, throws, scenes) and the Select+Start toggle. */
#ifdef PT_TRK_TEST
#include "trk/app.h"
#include "trk_test.h"

static uint32_t now_ms = 1000;
static uint32_t cur = 0;

/* press/hold/release helpers that go through pt_app_tick (the real path) */
static void tick_buttons(uint32_t held)
{
    pt_buttons_t b;
    pt_keyboard_t k;
    memset(&k, 0, sizeof k);
    b.held = held;
    b.pressed = 0; b.released = 0;
    now_ms += 17;
    pt_app_tick(&b, &k, now_ms);
}
static void keys(uint32_t held) { now_ms += 17; cur = held; pt_app_keys(held, now_ms); }
static void tap(uint32_t k) { keys(cur | k); keys(cur & ~k); }
static void hold(uint32_t k) { keys(cur | k); }
static void release(uint32_t k) { keys(cur & ~k); }
static void wait_ms(uint32_t ms) { now_ms += ms; }
static void audio(int frames) { int16_t buf[128]; while (frames > 0) { pt_app_render(buf, 64); frames -= 64; } }

int main(void)
{
    pt_ui_t *ui;
    pt_song_t *s;
    pt_seq_t *q;
    int i;

    trk_hal_reset();
    pt_app_init();
    ui = pt_app_ui(); s = pt_app_song(); q = pt_app_seq();
    trk_ev_clock_src = &q->sample_pos;

    SECTION("boots into SONG on the demo");
    CHECK_EQ(ui->view, PT_V_SONG);
    CHECK_EQ(s->song[0][0], 1);

    SECTION("Select cycles the ring, SHIFT+dir walks the map");
    tap(PT_K_SELECT); CHECK_EQ(ui->view, PT_V_CHAIN);
    tap(PT_K_SELECT); CHECK_EQ(ui->view, PT_V_PHRASE);
    for (i = 0; i < 6; i++) tap(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_MIXER);                     /* PROJECT, then MIXER, then SONG */
    tap(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_SONG);
    hold(PT_K_SHIFT); tap(PT_K_RIGHT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_CHAIN);
    CHECK_EQ(ui->chain_id, 1);                          /* followed the song cell */
    hold(PT_K_SHIFT); tap(PT_K_RIGHT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_PHRASE);
    CHECK_EQ(ui->phrase_id, 1);
    hold(PT_K_SHIFT); tap(PT_K_UP); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_GROOVE);
    hold(PT_K_SHIFT); tap(PT_K_DOWN); tap(PT_K_RIGHT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_INSTRUMENT);
    CHECK_EQ(ui->inst_id, 0);                           /* kick on step 0 of phrase 1 */
    hold(PT_K_SHIFT); tap(PT_K_RIGHT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_TABLE);
    CHECK_EQ(ui->table_id, 0);
    hold(PT_K_SHIFT); tap(PT_K_LEFT); tap(PT_K_LEFT); tap(PT_K_LEFT); tap(PT_K_LEFT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_SONG);

    SECTION("plain direction moves, EDIT on empty inserts the last chain");
    for (i = 0; i < 10; i++) tap(PT_K_DOWN);                              /* row 10: past the demo's end */
    tap(PT_K_RIGHT); tap(PT_K_RIGHT); tap(PT_K_RIGHT); tap(PT_K_RIGHT);   /* track 4 */
    CHECK_EQ(ui->song_row, 10); CHECK_EQ(ui->track, 4);
    CHECK_EQ(s->song[10][4], PT_NONE);
    wait_ms(500); tap(PT_K_EDIT);
    CHECK_EQ(s->song[10][4], ui->last_chain);

    SECTION("EDIT+dir nudges small and large");
    s->song[10][4] = 0x10;
    hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
    CHECK_EQ(s->song[10][4], 0x11);
    hold(PT_K_EDIT); tap(PT_K_UP); release(PT_K_EDIT);
    CHECK_EQ(s->song[10][4], 0x21);
    hold(PT_K_EDIT); tap(PT_K_LEFT); tap(PT_K_DOWN); release(PT_K_EDIT);
    CHECK_EQ(s->song[10][4], 0x10);

    SECTION("EDIT+OPTION cuts, double tap EDIT makes a new unused chain");
    hold(PT_K_EDIT); tap(PT_K_OPTION); release(PT_K_EDIT);
    CHECK_EQ(s->song[10][4], PT_NONE);
    CHECK_EQ(ui->last_chain, 0x10);
    wait_ms(500); tap(PT_K_EDIT); tap(PT_K_EDIT);
    CHECK_EQ(s->song[10][4], 0x11);                       /* first free chain: the demo ends at 0F, the first tap put 10 in */
    CHECK(pt_song_chain_empty(s, 0x11));

    SECTION("OPTION+DOWN jumps 16 rows, OPTION+RIGHT solos right");
    hold(PT_K_OPTION); tap(PT_K_DOWN); release(PT_K_OPTION);
    CHECK_EQ(ui->song_row, 26);
    hold(PT_K_OPTION); tap(PT_K_UP); release(PT_K_OPTION);
    CHECK_EQ(ui->song_row, 10);
    hold(PT_K_OPTION); tap(PT_K_RIGHT); release(PT_K_OPTION);
    audio(64);
    CHECK(q->t[4].solo && q->t[7].solo && !q->t[0].solo);
    hold(PT_K_OPTION); hold(PT_K_SHIFT); tap(PT_K_PLAY); release(PT_K_SHIFT); release(PT_K_OPTION);
    audio(64);
    CHECK(!q->t[4].solo);

    SECTION("mute hold: OPTION then SHIFT; release OPTION first latches");
    ui->song_row = 0; ui->track = 0;
    hold(PT_K_OPTION); hold(PT_K_SHIFT); audio(64);
    CHECK(q->t[0].mute);
    release(PT_K_SHIFT); audio(64);                    /* SHIFT first: mute ends */
    CHECK(!q->t[0].mute);
    release(PT_K_OPTION);
    hold(PT_K_OPTION); hold(PT_K_SHIFT); release(PT_K_OPTION); release(PT_K_SHIFT); audio(64);
    CHECK(q->t[0].mute);                               /* latched */
    hold(PT_K_OPTION); hold(PT_K_SHIFT); tap(PT_K_PLAY); release(PT_K_SHIFT); release(PT_K_OPTION); audio(64);
    CHECK(!q->t[0].mute);

    SECTION("solo hold: OPTION then PLAY");
    hold(PT_K_OPTION); hold(PT_K_PLAY); audio(64);
    CHECK(q->t[0].solo);
    release(PT_K_PLAY); audio(64);
    CHECK(!q->t[0].solo);
    release(PT_K_OPTION);

    SECTION("selection: SHIFT then OPTION, move, OPTION copies, SHIFT+EDIT pastes");
    ui->view = PT_V_PHRASE; ui->phrase_id = 0x20; ui->phrase_row = 0; ui->phrase_col = PT_PC_NOTE;
    hold(PT_K_SHIFT); tap(PT_K_OPTION); release(PT_K_SHIFT);
    CHECK(ui->sel_on);
    tap(PT_K_DOWN); tap(PT_K_DOWN); tap(PT_K_RIGHT); tap(PT_K_RIGHT);   /* 3 rows x 3 cols */
    tap(PT_K_OPTION);
    CHECK(!ui->sel_on);
    CHECK_EQ(ui->clip_rows, 3); CHECK_EQ(ui->clip_cols, 3);
    CHECK_EQ(ui->clip[0][0], PT_NOTE_FROM_MIDI(42));   /* the demo hats: closed, closed, open */
    CHECK(pt_song_phrase_empty(s, 2));
    ui->phrase_id = 2; ui->phrase_row = 4; ui->phrase_col = PT_PC_NOTE;
    hold(PT_K_SHIFT); tap(PT_K_EDIT); release(PT_K_SHIFT);
    CHECK_EQ(s->phrase[2].step[4].note, PT_NOTE_FROM_MIDI(42));
    CHECK_EQ(s->phrase[2].step[4].inst, 3);
    CHECK_EQ(s->phrase[2].step[6].note, PT_NOTE_FROM_MIDI(46));
    CHECK_EQ(s->phrase[2].step[6].inst, 13);
    CHECK_EQ(s->phrase[2].step[7].note, PT_NOTE_NONE);   /* three rows, no more */
    CHECK_EQ(s->phrase[2].step[3].note, PT_NOTE_NONE);

    SECTION("interpolate a single column selection");
    s->phrase[0x21].step[0].vel = 0x10; s->phrase[0x21].step[4].vel = 0x50;
    ui->phrase_id = 0x21; ui->phrase_row = 0; ui->phrase_col = PT_PC_VEL;
    hold(PT_K_SHIFT); tap(PT_K_OPTION); release(PT_K_SHIFT);
    for (i = 0; i < 4; i++) tap(PT_K_DOWN);
    hold(PT_K_SHIFT); tap(PT_K_EDIT); release(PT_K_SHIFT);
    CHECK_EQ(s->phrase[0x21].step[2].vel, 0x30);
    CHECK(!ui->sel_on);

    SECTION("clone: SHIFT+OPTION then EDIT on a phrase in the chain view");
    ui->view = PT_V_CHAIN; ui->chain_id = 1; ui->chain_pos = 0; ui->chain_col = 0;
    hold(PT_K_SHIFT); tap(PT_K_OPTION); tap(PT_K_EDIT); release(PT_K_SHIFT);
    CHECK(s->chain[1].phrase[0] != 1);
    CHECK_EQ(memcmp(&s->phrase[s->chain[1].phrase[0]], &s->phrase[1], sizeof(pt_phrase_t)), 0);
    s->chain[1].phrase[0] = 1;

    SECTION("note column: EDIT inserts, A+B on empty inserts OFF, octave nudge");
    ui->view = PT_V_PHRASE; ui->phrase_id = 0x22; ui->phrase_row = 0; ui->phrase_col = PT_PC_NOTE;
    wait_ms(500); tap(PT_K_EDIT);
    CHECK(PT_NOTE_IS_PITCH(s->phrase[0x22].step[0].note));
    hold(PT_K_EDIT); tap(PT_K_UP); release(PT_K_EDIT);
    CHECK_EQ(s->phrase[0x22].step[0].note, ui->last_note);
    CHECK_EQ(PT_NOTE_TO_MIDI(ui->last_note) % 12, PT_NOTE_TO_MIDI(PT_NOTE_FROM_MIDI(60)) % 12);
    tap(PT_K_DOWN);
    hold(PT_K_EDIT); tap(PT_K_OPTION); release(PT_K_EDIT);
    CHECK_EQ(s->phrase[0x22].step[1].note, PT_NOTE_OFF);

    SECTION("fx column steps through the M8 list");
    ui->phrase_row = 2; ui->phrase_col = PT_PC_FX1;
    wait_ms(500); tap(PT_K_EDIT);
    CHECK(s->phrase[0x22].step[2].fx[0] != 0);
    s->phrase[0x22].step[2].fx[0] = PT_FX_COUNT_BASE - 1;
    hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
    CHECK_EQ(s->phrase[0x22].step[2].fx[0], PT_FX_PARAM0);

    SECTION("PLAY in the phrase view loops the phrase; SHIFT+PLAY plays the song");
    ui->phrase_id = 1; ui->track = 0;
    tap(PT_K_PLAY); audio(64);
    CHECK(q->playing); CHECK_EQ(q->t[0].loop_mode, PT_LOOP_PHRASE);
    tap(PT_K_PLAY); audio(64);
    CHECK(!q->playing);
    hold(PT_K_SHIFT); tap(PT_K_PLAY); release(PT_K_SHIFT); audio(64);
    CHECK(q->playing); CHECK_EQ(q->t[0].loop_mode, PT_LOOP_SONG);
    tap(PT_K_PLAY); audio(64);
    CHECK(!q->playing);

    SECTION("instrument view: EDIT+PLAY previews, params edit");
    ui->view = PT_V_INSTRUMENT; ui->inst_id = 4; ui->inst_cursor = PT_IC_PARAM0;
    trk_ev_reset();
    hold(PT_K_EDIT); tap(PT_K_PLAY); release(PT_K_EDIT); audio(64);
    CHECK_EQ(trk_ev_count(EV_ON), 1);
    CHECK_EQ(trk_ev[0].inst, 4);
    s->inst[4].param[0] = 0x80;
    hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
    CHECK_EQ(s->inst[4].param[0], 0x81);
    hold(PT_K_EDIT); tap(PT_K_OPTION); release(PT_K_EDIT);
    CHECK_EQ(s->inst[4].param[0], 0x00);   /* A+B: back to the keys' stock TABLE byte (0 since the kinds got tables, 2026-10-21) */

    SECTION("project: tempo edit and save / load through the HAL");
    ui->view = PT_V_PROJECT; ui->project_cursor = PT_PR_TEMPO;
    hold(PT_K_EDIT); tap(PT_K_UP); release(PT_K_EDIT); audio(64);
    CHECK_EQ(s->bpm, 138);
    ui->project_cursor = PT_PR_SAVE; wait_ms(500); tap(PT_K_EDIT);
    CHECK(trk_hal_slot_len(0) > 0);
    s->bpm = 99;
    ui->project_cursor = PT_PR_LOAD; wait_ms(500); tap(PT_K_EDIT); tap(PT_K_EDIT);
    CHECK_EQ(s->bpm, 138);

    SECTION("Select+Start toggles PERFORM from anywhere, SHIFT+LEFT from SONG too");
    hold(PT_K_SELECT); tap(PT_K_PLAY); release(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_PERFORM); CHECK(ui->live);
    hold(PT_K_SELECT); tap(PT_K_PLAY); release(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_SONG); CHECK(!ui->live);
    hold(PT_K_SHIFT); tap(PT_K_LEFT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_PERFORM); CHECK(ui->live);

    SECTION("perform: d-pad moves, START cues the track chain, LEFT+START / A cue the row");
    ui->song_row = 0; ui->track = 0;
    s->live_quantize = PT_QUANT_BAR;
    tap(PT_K_DOWN); tap(PT_K_DOWN); tap(PT_K_RIGHT);
    CHECK_EQ(ui->song_row, 2); CHECK_EQ(ui->track, 1);
    tap(PT_K_PLAY); audio(64);
    CHECK(q->playing);
    CHECK_EQ(q->t[1].song_row, 2);                     /* stopped sequencer: landed now */
    CHECK(!q->t[0].active);                            /* only track 1 was cued */
    tap(PT_K_DOWN);
    hold(PT_K_LEFT); tap(PT_K_PLAY); release(PT_K_LEFT); audio(64);
    CHECK_EQ(q->cue_row_all, 3);
    CHECK_EQ(q->t[1].cue_row, 3);
    audio(96 * 1000 / 128 * 128 + 64 * 20);            /* past the bar at 138 BPM */
    for (i = 0; i < 2000; i++) { if (q->t[1].song_row == 3) break; audio(64); }
    CHECK_EQ(q->t[1].song_row, 3);
    CHECK_EQ(q->t[0].song_row, 3);
    tap(PT_K_UP); tap(PT_K_EDIT); audio(64);
    CHECK_EQ(q->cue_row_all, 2);
    CHECK_EQ(s->song[2][1], 0x0E);                     /* A never edited anything */

    SECTION("perform: R1 + d-pad / A / B toggle mute groups, R1+X opens all");
    hold(PT_K_GROUP); tap(PT_K_UP); release(PT_K_GROUP); audio(64);
    CHECK_EQ(ui->group_mask, 1u << PT_KIND_DRUM);
    CHECK_EQ(q->group_mute, 1u << PT_KIND_DRUM);
    CHECK(pt_seq_track_muted(q, 0));
    hold(PT_K_GROUP); tap(PT_K_DOWN); tap(PT_K_LEFT); tap(PT_K_RIGHT); tap(PT_K_EDIT); tap(PT_K_OPTION); release(PT_K_GROUP); audio(64);
    CHECK_EQ(ui->group_mask, 0x3F);
    hold(PT_K_GROUP); tap(PT_K_UP); release(PT_K_GROUP); audio(64);
    CHECK_EQ(ui->group_mask, 0x3E);
    hold(PT_K_GROUP); tap(PT_K_SHIFT); release(PT_K_GROUP); audio(64);
    CHECK_EQ(ui->group_mask, 0);
    CHECK_EQ(ui->song_row, 2);                         /* the d-pad did not move the cursor */

    SECTION("perform: Y + button throws while held, through pt_app_tick");
    trk_ev_reset();
    tick_buttons(PT_BTN_Y);
    tick_buttons(PT_BTN_Y | PT_BTN_A);
    CHECK_EQ(trk_ev_count(EV_THROW), 1);
    CHECK_EQ(trk_ev[0].param, PT_FX_FILTER_SWEEP); CHECK_EQ(trk_ev[0].value, 1);
    tick_buttons(PT_BTN_Y | PT_BTN_A | PT_BTN_UP);
    CHECK_EQ(trk_ev_count(EV_THROW), 2);
    CHECK_EQ(trk_ev[1].param, PT_FX_REVERB_WASH);
    CHECK_EQ(ui->song_row, 2);                         /* UP did not move while Y held */
    tick_buttons(PT_BTN_Y);
    CHECK_EQ(trk_ev_count(EV_THROW), 4);
    CHECK_EQ(trk_ev[2].value, 0); CHECK_EQ(trk_ev[3].value, 0);
    tick_buttons(PT_BTN_Y | PT_BTN_B); tick_buttons(PT_BTN_Y | PT_BTN_X); tick_buttons(PT_BTN_Y | PT_BTN_DOWN);
    tick_buttons(PT_BTN_Y | PT_BTN_LEFT); tick_buttons(PT_BTN_Y | PT_BTN_RIGHT); tick_buttons(0);
    CHECK_EQ(trk_ev_count(EV_THROW), 14);
    keys(0);

    SECTION("perform: a scene with latched fx throws it when it lands");
    trk_ev_reset();
    s->live_quantize = PT_QUANT_NOW;
    s->scene[3].mute_mask = 0x03;                      /* BREAK latches the wash; give it mutes 1+2 too */
    s->scene[0].mute_mask = 0x68;                      /* and INTRO a different mask to land on after */
    hold(PT_K_SELECT); tap(PT_K_UP); release(PT_K_SELECT);
    CHECK_EQ(ui->scene_id, 5);                         /* previous used scene from 0 wraps to OUTRO */
    hold(PT_K_SELECT); tap(PT_K_UP); tap(PT_K_UP); release(PT_K_SELECT);
    CHECK_EQ(ui->scene_id, 3);
    for (i = 0; i < 400; i++) { audio(64); tick_buttons(0); if (q->scene_mute) break; }
    CHECK_EQ(q->scene_mute, 0x03);
    CHECK(trk_ev_find(EV_THROW, 0) != 0);
    CHECK_EQ(trk_ev_find(EV_THROW, 0)->param, PT_FX_REVERB_WASH);
    CHECK_EQ(trk_ev_find(EV_THROW, 0)->value, 1);
    hold(PT_K_SELECT); tap(PT_K_DOWN); tap(PT_K_DOWN); tap(PT_K_DOWN); release(PT_K_SELECT);
    CHECK_EQ(ui->scene_id, 0);                         /* next used scene from OUTRO wraps to 0 */
    for (i = 0; i < 400; i++) { audio(64); tick_buttons(0); if (q->scene_mute != 0x03) break; }
    CHECK_EQ(q->scene_mute, 0x68);                     /* INTRO's mask replaces BREAK's */

    SECTION("perform: B then L1 mutes the cursor track, SHIFT+RIGHT leaves");
    ui->track = 2;
    hold(PT_K_OPTION); hold(PT_K_SHIFT); release(PT_K_OPTION); release(PT_K_SHIFT); audio(64);
    CHECK(q->t[2].mute);
    hold(PT_K_OPTION); hold(PT_K_SHIFT); tap(PT_K_PLAY); release(PT_K_SHIFT); release(PT_K_OPTION); audio(64);
    CHECK(!q->t[2].mute);
    hold(PT_K_SHIFT); tap(PT_K_RIGHT); release(PT_K_SHIFT);
    CHECK_EQ(ui->view, PT_V_SONG); CHECK(!ui->live);

    SECTION("scene: a new scene is used the moment it gets content, and PERFORM steps onto it");
    for (i = 0; i < 6; i++) tap(PT_K_SELECT);          /* SONG -> CHAIN -> PHRASE -> INSTRUMENT -> TABLE -> GROOVE -> SCENE */
    CHECK_EQ(ui->view, PT_V_SCENE);
    CHECK(!s->scene[6].used); CHECK(!s->scene[7].used); CHECK(!s->scene[8].used);
    ui->scene_id = 6; ui->scene_col = 0;               /* ROW column: hold A + RIGHT gives it row 1 */
    hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
    CHECK_EQ(s->scene[6].song_row, 1); CHECK(s->scene[6].used);
    ui->scene_id = 7; ui->scene_col = 1;               /* a mute digit: tap A sets it */
    wait_ms(500); tap(PT_K_EDIT);
    CHECK_EQ(s->scene[7].mute_mask, 0x01); CHECK(s->scene[7].used);
    ui->scene_id = 8; ui->scene_col = 9 + PT_FX_DELAY_THROW;   /* an fx letter: tap A latches it */
    wait_ms(500); tap(PT_K_EDIT);
    CHECK_EQ(s->scene[8].fx_latch, 1u << PT_FX_DELAY_THROW); CHECK(s->scene[8].used);
    ui->scene_id = 9; ui->scene_col = 0;               /* moving the cursor over an empty scene makes nothing */
    tap(PT_K_DOWN); tap(PT_K_UP);
    CHECK(!s->scene[9].used);
    for (i = 0; i < 3; i++) tap(PT_K_SELECT);          /* PROJECT -> MIXER -> SONG */
    CHECK_EQ(ui->view, PT_V_SONG);
    hold(PT_K_SELECT); tap(PT_K_PLAY); release(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_PERFORM);
    ui->scene_id = 5;                                   /* OUTRO, the demo's last scene */
    hold(PT_K_SELECT); tap(PT_K_DOWN); release(PT_K_SELECT);
    CHECK_EQ(ui->scene_id, 6); CHECK_EQ(ui->song_row, 1);
    hold(PT_K_SELECT); tap(PT_K_DOWN); tap(PT_K_DOWN); release(PT_K_SELECT);
    CHECK_EQ(ui->scene_id, 8);
    hold(PT_K_SELECT); tap(PT_K_DOWN); release(PT_K_SELECT);
    CHECK_EQ(ui->scene_id, 0);                          /* 9 is still empty: wraps to INTRO */
    hold(PT_K_SELECT); tap(PT_K_PLAY); release(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_SONG); CHECK(!ui->live);

    SECTION("MIXER: RIGHT past T8 opens the master page, its keys edit the knobs, LEFT and SELECT leave");
    for (i = 0; i < 8; i++) tap(PT_K_SELECT);          /* SONG -> ... -> PROJECT -> MIXER */
    CHECK_EQ(ui->view, PT_V_MIXER); CHECK_EQ(ui->mixer_page, 0);
    CHECK(trk_master_n >= PT_MK_COUNT);                 /* boot sent every knob */
    CHECK(trk_master_last[PT_MK_LEVEL] == 0xCC / 255.f);
    CHECK(trk_master_last[PT_MK_DUCK] == pt_master_default_byte(PT_MK_DUCK) / 255.f);
    ui->track = 6;
    tap(PT_K_RIGHT); CHECK_EQ(ui->track, 7); CHECK_EQ(ui->mixer_page, 0);
    tap(PT_K_RIGHT); CHECK_EQ(ui->mixer_page, 1); CHECK_EQ(ui->track, 7);
    CHECK_EQ(ui->view, PT_V_MIXER);
    CHECK_EQ(pt_page(ui, s), PT_PAGE_NONE);             /* a plain text page, not the desk */
    ui->master_cursor = 0;
    tap(PT_K_UP); CHECK_EQ(ui->master_cursor, 0);       /* clamps at the top */
    for (i = 0; i < PT_MK_DUCK; i++) tap(PT_K_DOWN);
    CHECK_EQ(ui->master_cursor, PT_MK_DUCK);
    tap(PT_K_UP); CHECK_EQ(ui->master_cursor, PT_MK_DUCK - 1); tap(PT_K_DOWN);
    {
        int n0 = trk_master_n, d = pt_master_default_byte(PT_MK_DUCK);
        hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
        CHECK_EQ(s->master[PT_MK_DUCK], d + 1);
        CHECK_EQ(trk_master_n, n0 + 1);
        CHECK(trk_master_last[PT_MK_DUCK] == (d + 1) / 255.f);
        hold(PT_K_EDIT); tap(PT_K_UP); release(PT_K_EDIT);
        CHECK_EQ(s->master[PT_MK_DUCK], d + 17);
        hold(PT_K_EDIT); tap(PT_K_DOWN); tap(PT_K_DOWN); release(PT_K_EDIT);
        CHECK_EQ(s->master[PT_MK_DUCK], d - 15);
        hold(PT_K_EDIT); tap(PT_K_LEFT); release(PT_K_EDIT);
        CHECK_EQ(s->master[PT_MK_DUCK], d - 16);
        CHECK(trk_master_last[PT_MK_DUCK] == (d - 16) / 255.f);
        CHECK_EQ(trk_master_n, n0 + 5);
        CHECK_EQ(ui->master_cursor, PT_MK_DUCK);        /* A + direction never moved the cursor */
        CHECK_EQ(ui->mixer_page, 1);
        hold(PT_K_EDIT); tap(PT_K_OPTION); release(PT_K_EDIT);   /* A then B: the shipped byte */
        CHECK_EQ(s->master[PT_MK_DUCK], d);
        CHECK(trk_master_last[PT_MK_DUCK] == d / 255.f);
        CHECK(strcmp(ui->msg, "DUCK 80  DEFAULT") == 0);
        ui->master_cursor = PT_MK_WIDE; s->master[PT_MK_WIDE] = 0xF8;
        hold(PT_K_EDIT); tap(PT_K_UP); release(PT_K_EDIT);
        CHECK_EQ(s->master[PT_MK_WIDE], 0xFF);          /* clamps */
        CHECK(trk_master_last[PT_MK_WIDE] == 1.f);
        hold(PT_K_OPTION); tap(PT_K_EDIT); release(PT_K_OPTION);  /* B then A resets too */
        CHECK_EQ(s->master[PT_MK_WIDE], pt_master_default_byte(PT_MK_WIDE));
        CHECK_EQ(s->track_vol[7], PT_TRACK_VOL_UNITY);  /* T8's fader was never touched */
        CHECK(!q->t[7].mute); CHECK(!q->t[7].solo);
    }
    tap(PT_K_LEFT); CHECK_EQ(ui->mixer_page, 0); CHECK_EQ(ui->track, 7); CHECK_EQ(ui->view, PT_V_MIXER);
    tap(PT_K_LEFT); CHECK_EQ(ui->track, 6);
    ui->track = 7; tap(PT_K_RIGHT); CHECK_EQ(ui->mixer_page, 1);
    tap(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_SONG); CHECK_EQ(ui->mixer_page, 0);
    for (i = 0; i < 8; i++) tap(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_MIXER); CHECK_EQ(ui->mixer_page, 0);   /* the MIXER opens on its strips */
    tap(PT_K_SELECT);
    CHECK_EQ(ui->view, PT_V_SONG);

    SECTION("PROJECT: the DEMO row picks POCKET HOUSE or MIX CHECK, a double tap loads it; NEW still works");
    for (i = 0; i < 7; i++) tap(PT_K_SELECT);          /* SONG -> ... -> PROJECT */
    CHECK_EQ(ui->view, PT_V_PROJECT);
    ui->project_cursor = PT_PR_DEMO;
    CHECK_EQ(ui->demo_pick, 0);
    hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
    CHECK_EQ(ui->demo_pick, 1);
    hold(PT_K_EDIT); tap(PT_K_LEFT); release(PT_K_EDIT);
    CHECK_EQ(ui->demo_pick, 0);
    hold(PT_K_EDIT); tap(PT_K_RIGHT); release(PT_K_EDIT);
    CHECK_EQ(ui->demo_pick, 1);
    wait_ms(500); tap(PT_K_EDIT);
    CHECK(strcmp(ui->msg, "DOUBLE TAP A TO LOAD THE DEMO") == 0);
    CHECK(strcmp(s->name, "POCKET HOUSE") == 0);        /* a single tap loads nothing */
    {
        int n0 = trk_master_n;
        wait_ms(500); tap(PT_K_EDIT); tap(PT_K_EDIT);
        CHECK(strcmp(s->name, "MIX CHECK") == 0);
        CHECK_EQ(s->song[22][7], 0x0C); CHECK_EQ(s->song[0][2], 0x0E);
        CHECK(strcmp(ui->msg, "DEMO LOADED") == 0);
        CHECK(trk_master_n >= n0 + PT_MK_COUNT);        /* the knobs went to the engine */
        audio(64);                                      /* the stop lands on the next block */
        CHECK(!q->playing);
    }
    ui->project_cursor = PT_PR_NEW;
    wait_ms(500); tap(PT_K_EDIT); tap(PT_K_EDIT);
    CHECK(strcmp(s->name, "NEW SONG") == 0);
    CHECK_EQ(s->song[0][0], PT_NONE);
    ui->project_cursor = PT_PR_DEMO;
    CHECK_EQ(ui->demo_pick, 1);                         /* the pick is the UI's, a new song keeps it */
    hold(PT_K_EDIT); tap(PT_K_LEFT); release(PT_K_EDIT);
    CHECK_EQ(ui->demo_pick, 0);
    wait_ms(500); tap(PT_K_EDIT); tap(PT_K_EDIT);
    CHECK(strcmp(s->name, "POCKET HOUSE") == 0); CHECK_EQ(s->song[0][0], 1);
    hold(PT_K_EDIT); tap(PT_K_OPTION); release(PT_K_EDIT);   /* A+B: the default pick */
    CHECK_EQ(ui->demo_pick, 0);
    for (i = 0; i < 2; i++) tap(PT_K_SELECT);          /* MIXER -> SONG */
    CHECK_EQ(ui->view, PT_V_SONG);

    SECTION("audio render splits blocks at ticks and always fills the buffer");
    {
        int16_t buf[128];
        for (i = 0; i < 128; i++) buf[i] = 1234;
        pt_app_render(buf, 64);
        for (i = 0; i < 128; i++) if (buf[i] != 0) break;
        CHECK_EQ(i, 128);
    }

    TEST_END("trk_perf_test");
}
#else
int main(void) { return 0; }
#endif
