/* screens.c: SONG, CHAIN, PHRASE, INSTRUMENT, TABLE, GROOVE, SCENE, PROJECT
 * and PERFORM. Layout is in 6x8 character cells: 53 columns x 30 rows.
 * Row 0 is the title, rows 2..27 the body, rows 28..29 help and messages. */
#include <string.h>
#include "screens.h"
#include "draw.h"

#define GRID_Y 16            /* first body row */
const char *pt_app_ui_stats(void);   /* trk/app.c: worst draw and frame gap, SONG and MIXER */
const char *pt_hal_diag_synth(void);
const char *pt_hal_diag_frame(void);
#define FOOT_Y 224
#define MSG_Y 232

/* ----------------------------------------------------------- helpers */

static void hex2(uint8_t v, char *o) { pt_hex2(v, o); }

static void dec_str(int v, char *o, int width)
{
    char tmp[8];
    int n = 0, neg = v < 0, i;
    if (neg) v = -v;
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 7);
    if (neg) tmp[n++] = '-';
    for (i = n; i < width; i++) *o++ = ' ';
    while (n) *o++ = tmp[--n];
    *o = 0;
}

static void str_cat(char *d, const char *s)
{
    while (*d) d++;
    while (*s) *d++ = *s++;
    *d = 0;
}

static void str_copy_n(char *d, const char *s, int n)
{
    int i = 0;
    while (i < n - 1 && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}

/* A cell: text with a state. */
enum { ST_NORMAL = 0, ST_CURSOR, ST_SEL, ST_PLAY };

static void cell(int x, int y, const char *s, int state, int dim)
{
    uint8_t fg = dim ? PT_C_DIM : PT_C_TEXT, bg = PT_C_NONE;
    if (state == ST_CURSOR) { fg = PT_C_CURSOR_TXT; bg = PT_C_ACCENT; }
    else if (state == ST_SEL) { fg = PT_C_WHITE; bg = PT_C_SEL; }
    else if (state == ST_PLAY) { bg = PT_C_PLAY; if (dim) fg = PT_C_TEXT; }
    pt_text(x, y, s, fg, bg);
}

static int in_sel(const pt_ui_t *ui, int row, int col)
{
    int r = 0, c = 0, r0, r1, c0, c1;
    if (!ui->sel_on) return 0;
    switch (ui->view) {
    case PT_V_SONG: r = ui->song_row; c = ui->track; break;
    case PT_V_CHAIN: r = ui->chain_pos; c = ui->chain_col; break;
    case PT_V_PHRASE: r = ui->phrase_row; c = ui->phrase_col; break;
    case PT_V_TABLE: r = ui->table_row; c = ui->table_col; break;
    case PT_V_GROOVE: r = ui->groove_row; c = 0; break;
    case PT_V_SCENE: r = ui->scene_id; c = ui->scene_col; break;
    default: return 0;
    }
    r0 = ui->sel_r0 < r ? ui->sel_r0 : r; r1 = ui->sel_r0 < r ? r : ui->sel_r0;
    c0 = ui->sel_c0 < c ? ui->sel_c0 : c; c1 = ui->sel_c0 < c ? c : ui->sel_c0;
    return row >= r0 && row <= r1 && col >= c0 && col <= c1;
}

static int state_for(const pt_ui_t *ui, int row, int col, int cur_r, int cur_c, int play)
{
    if (row == cur_r && col == cur_c) return ST_CURSOR;
    if (in_sel(ui, row, col)) return ST_SEL;
    if (play) return ST_PLAY;
    return ST_NORMAL;
}

static void title(const char *name, const char *id, const pt_seq_t *seq, const pt_ui_t *ui)
{
    char buf[24];
    pt_fill(0, 0, PT_W, 9, PT_C_PANEL);
    pt_text(0, 0, name, PT_C_ACCENT, PT_C_NONE);
    pt_text(PT_CX(11), 0, id, PT_C_TEXT, PT_C_NONE);
    if (ui->live) pt_text(PT_CX(28), 0, "LIVE", PT_C_CUE, PT_C_NONE);
    buf[0] = 0;
    str_cat(buf, seq->playing ? ">" : "#");
    pt_text(PT_CX(38), 0, buf, seq->playing ? PT_C_GREEN : PT_C_DIM, PT_C_NONE);
    dec_str(seq->bpm, buf, 3); str_cat(buf, " BPM");
    pt_text(PT_CX(40), 0, buf, PT_C_TEXT, PT_C_NONE);
    {
        char b2[8];
        dec_str((int)pt_seq_bar(seq) + 1, b2, 3);
        pt_text(PT_CX(48), 0, b2, PT_C_DIM, PT_C_NONE);
        b2[0] = '.'; b2[1] = (char)('1' + pt_seq_beat(seq)); b2[2] = 0;
        pt_text(PT_CX(51), 0, b2, PT_C_DIM, PT_C_NONE);
    }
}

/* Bottom right mini map, like the M8's. */
static void minimap(int view)
{
    static const int8_t pos[PT_V_COUNT][2] = {
        {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {3, 0}, {4, 0}, {1, 0}, {0, 1}, {2, 0}};
    int v, x0 = PT_W - 6 * 7, y0 = FOOT_Y + 2;
    for (v = 0; v < PT_V_COUNT; v++) {
        int x = x0 + pos[v][0] * 7, y = y0 + pos[v][1] * 7;
        pt_fill(x, y, 5, 5, v == view ? PT_C_ACCENT : PT_C_DIM);
    }
}

static void footer(const pt_ui_t *ui, const char *help)
{
    pt_fill(0, FOOT_Y, PT_W, PT_H - FOOT_Y, PT_C_PANEL);
    if (help) {
        char clipped[48];   /* the mini map owns the last 7 columns */
        int i;
        for (i = 0; i < 46 && help[i]; i++) clipped[i] = help[i];
        clipped[i] = 0;
        pt_text(0, FOOT_Y, clipped, PT_C_DIM, PT_C_NONE);
    }
    if (ui->msg[0]) pt_text(0, MSG_Y, ui->msg, PT_C_ACCENT, PT_C_NONE);
    minimap(ui->view);
}

static void hexdec(uint8_t v, char *o)
{
    char h[3], d[8];
    hex2(v, h);
    o[0] = 0;
    str_cat(o, h); str_cat(o, " = ");
    dec_str(v, d, 1); str_cat(o, d);
}

/* --------------------------------------------------------------- SONG */

static void track_header(int y, const pt_seq_t *seq, const pt_ui_t *ui, int x0, int pitch)
{
    int t;
    for (t = 0; t < PT_TRACKS; t++) {
        char b[3] = {'T', (char)('1' + t), 0};
        uint8_t c = PT_C_DIM;
        if (seq->t[t].solo) c = PT_C_GREEN;
        else if (pt_seq_track_muted(seq, t)) c = PT_C_RED;
        else if (t == ui->track) c = PT_C_ACCENT;
        pt_text(x0 + t * pitch, y, b, c, PT_C_NONE);
    }
}

static void draw_song(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int i, t;
    char b[8];
    title("SONG", "", seq, ui);
    track_header(GRID_Y - 8, seq, ui, PT_CX(3), 20);
    for (i = 0; i < 16; i++) {
        int row = ui->song_scroll + i, y = GRID_Y + i * 8;
        if (row >= PT_SONG_ROWS) break;
        hex2((uint8_t)row, b);
        pt_text(0, y, b, row == ui->song_row ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        for (t = 0; t < PT_TRACKS; t++) {
            uint8_t c = s->song[row][t];
            int play = seq->playing && seq->t[t].active && seq->t[t].song_row == row && seq->t[t].loop_mode == PT_LOOP_SONG;
            int cued = seq->t[t].cue_row == row;
            int st = state_for(ui, row, t, ui->song_row, ui->track, play);
            if (c == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2(c, b);
            if (cued && st == ST_NORMAL && ui->blink) pt_text(PT_CX(3) + t * 20, y, b, PT_C_CUE, PT_C_NONE);
            else cell(PT_CX(3) + t * 20, y, b, st, c == PT_NONE || pt_song_chain_empty(s, c));
        }
    }
    /* right panel: tracks and kinds */
    {
        int x = PT_CX(30);
        pt_text(x, GRID_Y - 8, "TRACK  GROUP   CHAIN", PT_C_DIM, PT_C_NONE);
        for (t = 0; t < PT_TRACKS; t++) {
            int y = GRID_Y + t * 8;
            char line[24];
            uint8_t c = s->song[ui->song_row][t];
            line[0] = 'T'; line[1] = (char)('1' + t); line[2] = ' '; line[3] = 0;
            str_cat(line, pt_seq_track_muted(seq, t) ? "MUTE " : seq->t[t].solo ? "SOLO " : "     ");
            str_cat(line, pt_kind_name(s->track_kind[t]));
            pt_text(x, y, line, t == ui->track ? PT_C_TEXT : PT_C_DIM, PT_C_NONE);
            if (c == PT_NONE) pt_text(x + PT_CX(15), y, "--", PT_C_DIM, PT_C_NONE);
            else { hex2(c, b); pt_text(x + PT_CX(15), y, b, PT_C_TEXT, PT_C_NONE); }
        }
        pt_text(x, GRID_Y + 9 * 8, "QUANTIZE", PT_C_DIM, PT_C_NONE);
        pt_text(x + PT_CX(9), GRID_Y + 9 * 8, s->live_quantize == PT_QUANT_BAR ? "BAR" : s->live_quantize == PT_QUANT_NOW ? "NOW" : "CHAIN END", PT_C_TEXT, PT_C_NONE);
        pt_text(x, GRID_Y + 11 * 8, "L1+LEFT  PERFORM", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 12 * 8, "L1+RIGHT CHAIN", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 13 * 8, "L1+UP    PROJECT", PT_C_DIM, PT_C_NONE);
    }
    footer(ui, ui->live ? "LIVE: START CUES TRACK  LEFT+START CUES ROW"
                        : "A+DIR EDIT  A A NEW  L1+B SELECT  L1+A PASTE");
}

/* -------------------------------------------------------------- CHAIN */

static void draw_chain(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int i;
    char id[8], b[8];
    const pt_chain_t *ch = &s->chain[ui->chain_id];
    hex2((uint8_t)ui->chain_id, id);
    if (pt_song_chain_used(s, ui->chain_id) > 1) str_cat(id, "*");
    title("CHAIN", id, seq, ui);
    pt_text(0, GRID_Y - 8, "  PH TSP", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_CHAIN_LEN; i++) {
        int y = GRID_Y + i * 8;
        int play = seq->playing && seq->t[ui->track].active && seq->t[ui->track].chain == ui->chain_id && seq->t[ui->track].step == i;
        b[0] = (char)(i < 10 ? '0' + i : 'A' + i - 10); b[1] = 0;
        pt_text(0, y, b, i == ui->chain_pos ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        if (ch->phrase[i] == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2(ch->phrase[i], b);
        cell(PT_CX(2), y, b, state_for(ui, i, 0, ui->chain_pos, ui->chain_col, play), ch->phrase[i] == PT_NONE || pt_song_phrase_empty(s, ch->phrase[i]));
        hex2((uint8_t)ch->transpose[i], b);
        cell(PT_CX(5), y, b, state_for(ui, i, 1, ui->chain_pos, ui->chain_col, play), ch->transpose[i] == 0);
    }
    {
        int x = PT_CX(12);
        char line[32];
        line[0] = 0; str_cat(line, "TRACK "); b[0] = (char)('1' + ui->track); b[1] = 0; str_cat(line, b);
        pt_text(x, GRID_Y, line, PT_C_TEXT, PT_C_NONE);
        line[0] = 0; str_cat(line, "SONG ROW "); hex2((uint8_t)ui->song_row, b); str_cat(line, b);
        pt_text(x, GRID_Y + 8, line, PT_C_DIM, PT_C_NONE);
        if (ch->transpose[ui->chain_pos] && ui->chain_col == 1) {
            line[0] = 0; str_cat(line, "TRANSPOSE "); dec_str(ch->transpose[ui->chain_pos], b, 1); str_cat(line, b); str_cat(line, " SEMITONES");
            pt_text(x, GRID_Y + 24, line, PT_C_TEXT, PT_C_NONE);
        }
        pt_text(x, GRID_Y + 40, "A ON -- INSERTS LAST PHRASE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 48, "A A      NEW EMPTY PHRASE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 56, "L1+B, A  CLONE PHRASE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 64, "B+UP/DN  PREV/NEXT CHAIN", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 72, "B+LT/RT  PREV/NEXT TRACK", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 88, "START    PLAY THIS CHAIN", PT_C_DIM, PT_C_NONE);
    }
    footer(ui, "A+DIR EDIT  A+B CUT  L1+B SELECT  L1+A PASTE");
}

/* ------------------------------------------------------------- PHRASE */

static const int phrase_colx[PT_PC_COUNT] = {2, 6, 9, 12, 15, 18, 21, 24, 27};

static void draw_phrase(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int i, c;
    char id[8], b[8];
    const pt_phrase_t *ph = &s->phrase[ui->phrase_id];
    const pt_seq_track_t *tr = &seq->t[ui->track];
    int kind = PT_KIND_KEYS, inst_shown = -1;
    for (i = ui->phrase_row; i >= 0; i--) if (ph->step[i].inst != PT_NONE) { inst_shown = ph->step[i].inst; break; }
    if (inst_shown < 0 && tr->inst != PT_NONE) inst_shown = tr->inst;
    if (inst_shown >= 0) kind = s->inst[inst_shown].kind;
    hex2((uint8_t)ui->phrase_id, id);
    if (pt_song_phrase_used(s, ui->phrase_id) > 1) str_cat(id, "*");
    title("PHRASE", id, seq, ui);
    pt_text(0, GRID_Y - 8, "  N   V  I  FX1   FX2   FX3", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_STEPS; i++) {
        int y = GRID_Y + i * 8;
        const pt_step_t *st = &ph->step[i];
        int play = seq->playing && tr->active && tr->phrase == ui->phrase_id && tr->row == i;
        b[0] = (char)(i < 10 ? '0' + i : 'A' + i - 10); b[1] = 0;
        pt_text(0, y, b, i == ui->phrase_row ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        pt_note_name(st->note, b);
        cell(PT_CX(phrase_colx[0]), y, b, state_for(ui, i, PT_PC_NOTE, ui->phrase_row, ui->phrase_col, play), st->note == PT_NOTE_NONE);
        if (st->vel == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2(st->vel, b);
        cell(PT_CX(phrase_colx[1]), y, b, state_for(ui, i, PT_PC_VEL, ui->phrase_row, ui->phrase_col, play), st->vel == PT_NONE);
        if (st->inst == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2(st->inst, b);
        cell(PT_CX(phrase_colx[2]), y, b, state_for(ui, i, PT_PC_INST, ui->phrase_row, ui->phrase_col, play), st->inst == PT_NONE);
        for (c = 0; c < PT_FX_COLS; c++) {
            int col = PT_PC_FX1 + c * 2;
            pt_fx_name(st->fx[c], kind, b);
            cell(PT_CX(phrase_colx[col]), y, b, state_for(ui, i, col, ui->phrase_row, ui->phrase_col, play), st->fx[c] == PT_FX_NONE);
            hex2(st->fxv[c], b);
            cell(PT_CX(phrase_colx[col + 1]), y, b, state_for(ui, i, col + 1, ui->phrase_row, ui->phrase_col, play), st->fx[c] == PT_FX_NONE);
        }
    }
    /* right panel */
    {
        int x = PT_CX(31);
        char line[24];
        line[0] = 0; str_cat(line, "TRACK "); b[0] = (char)('1' + ui->track); b[1] = 0; str_cat(line, b);
        str_cat(line, "  CHAIN "); hex2((uint8_t)ui->chain_id, b); str_cat(line, b);
        pt_text(x, GRID_Y, line, PT_C_TEXT, PT_C_NONE);
        line[0] = 0; str_cat(line, "STEP "); b[0] = (char)(ui->chain_pos < 10 ? '0' + ui->chain_pos : 'A' + ui->chain_pos - 10); b[1] = 0; str_cat(line, b);
        str_cat(line, "  GROOVE "); hex2(tr->groove, b); str_cat(line, b);
        pt_text(x, GRID_Y + 8, line, PT_C_DIM, PT_C_NONE);
        if (inst_shown >= 0) {
            const pt_instrument_t *in = &s->inst[inst_shown];
            line[0] = 0; str_cat(line, "INST "); hex2((uint8_t)inst_shown, b); str_cat(line, b); str_cat(line, " ");
            str_cat(line, in->name[0] ? in->name : "(NO NAME)");
            pt_text(x, GRID_Y + 24, line, PT_C_ACCENT, PT_C_NONE);
            pt_text(x, GRID_Y + 32, pt_kind_name(in->kind), PT_C_TEXT, PT_C_NONE);
            line[0] = 0; str_cat(line, "TABLE "); hex2(in->table, b); str_cat(line, b);
            str_cat(line, " TIC "); hex2(in->table_tic, b); str_cat(line, b);
            pt_text(x, GRID_Y + 40, line, PT_C_DIM, PT_C_NONE);
        } else pt_text(x, GRID_Y + 24, "NO INSTRUMENT YET", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 56, "A+LT/RT  SEMITONE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 64, "A+UP/DN  OCTAVE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 72, "A+B      CUT / NOTE OFF", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 80, "A A      NEW INSTRUMENT", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 88, "B+UP/DN  PREV/NEXT PHRASE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 96, "START    PLAY PHRASE", PT_C_DIM, PT_C_NONE);
    }
    /* footer: command help or hex to decimal */
    {
        const pt_step_t *st = &ph->step[ui->phrase_row];
        char line[128], hb[16];
        line[0] = 0;
        if (ui->phrase_col >= PT_PC_FX1) {
            int f = (ui->phrase_col - PT_PC_FX1) / 2;
            if (st->fx[f]) {
                pt_fx_name(st->fx[f], kind, b); str_cat(line, b); str_cat(line, ": ");
                str_cat(line, pt_fx_help(st->fx[f]));
                if (!pt_fx_implemented(st->fx[f])) str_cat(line, " [NOT YET]");
            } else str_cat(line, "A INSERTS A COMMAND, A+UP/DN STEPS THE LIST");
        } else if (ui->phrase_col == PT_PC_VEL && st->vel != PT_NONE) {
            str_cat(line, "VELOCITY "); hexdec(st->vel, hb); str_cat(line, hb);
        } else if (ui->phrase_col == PT_PC_NOTE) {
            str_cat(line, "A ON --- INSERTS A NOTE. A+B ON --- INSERTS OFF");
        } else str_cat(line, "A+DIR EDIT  A+B CUT  L1+B SELECT  L1+A PASTE");
        footer(ui, line);
    }
}

/* ---------------------------------------------------------- INSTRUMENT */

static void draw_instrument(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    const pt_instrument_t *in = &s->inst[ui->inst_id];
    char id[16], b[8], line[32];
    int i;
    static const char *labels[PT_IC_PARAM0] = {"NAME", "TYPE", "PRESET", "VOLUME", "TRANSP.", "TABLE TIC", "TABLE", "MIDI CH"};
    hex2((uint8_t)ui->inst_id, id);
    str_cat(id, " "); str_cat(id, in->used ? in->name : "(NONE)");
    title("INST", id, seq, ui);
    for (i = 0; i < PT_IC_PARAM0; i++) {
        int y = GRID_Y + i * 8, cur = ui->inst_cursor == i;
        pt_text(0, y, labels[i], PT_C_DIM, PT_C_NONE);
        line[0] = 0;
        switch (i) {
        case PT_IC_NAME: str_cat(line, in->name[0] ? in->name : "           "); break;
        case PT_IC_TYPE: str_cat(line, in->used ? pt_kind_name(in->kind) : "NONE"); break;
        case PT_IC_PRESET: hex2(in->preset, b); str_cat(line, b); break;
        case PT_IC_VOLUME: hex2(in->volume, b); str_cat(line, b); break;
        case PT_IC_TRANSP: str_cat(line, in->transp ? "ON" : "OFF"); break;
        case PT_IC_TIC: hex2(in->table_tic, b); str_cat(line, b); break;
        case PT_IC_TABLE: hex2(in->table, b); str_cat(line, b); break;
        case PT_IC_MIDICH: dec_str(in->midi_ch + 1, b, 2); str_cat(line, b); break;
        }
        if (i == PT_IC_NAME && cur) {
            int k;
            for (k = 0; k < PT_NAME_LEN - 1; k++) {
                char ch[2] = {in->name[k] ? in->name[k] : ' ', 0};
                cell(PT_CX(10) + k * 6, y, ch, k == ui->name_pos ? ST_CURSOR : ST_SEL, 0);
            }
        } else cell(PT_CX(10), y, line, cur ? ST_CURSOR : ST_NORMAL, 0);
    }
    pt_text(0, GRID_Y + 9 * 8, "PARAMETERS  (P0..PF ALSO LIVE AS FX COMMANDS)", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_INST_PARAMS; i++) {
        int col = i & 1, row = i >> 1;
        int x = col ? PT_CX(26) : 0, y = GRID_Y + 10 * 8 + row * 8;
        int cur = ui->inst_cursor == PT_IC_PARAM0 + i;
        b[0] = 'P'; b[1] = (char)(i < 10 ? '0' + i : 'A' + i - 10); b[2] = 0;
        pt_text(x, y, b, PT_C_DIM, PT_C_NONE);
        pt_text(x + PT_CX(3), y, pt_param_name(in->kind, i), PT_C_TEXT, PT_C_NONE);
        hex2(in->param[i], b);
        cell(x + PT_CX(7), y, b, cur ? ST_CURSOR : ST_NORMAL, 0);
        pt_fill(x + PT_CX(10), y + 2, 64, 4, PT_C_PANEL);
        pt_fill(x + PT_CX(10), y + 2, in->param[i] / 4, 4, cur ? PT_C_ACCENT : PT_C_ACCENT_DK);
    }
    footer(ui, in->used && (in->kind == PT_KIND_SYNTH || in->kind == PT_KIND_DRUM || in->kind == PT_KIND_BASS) ? "A+DIR EDIT  A+B DEFAULT  A+START PLAY  B PANEL"
                                                    : "A+DIR EDIT  A+B DEFAULT  A+START PREVIEW  L1+B COPY");
}

/* -------------------------------------------------------------- TABLE */

static const int table_colx[PT_TC_COUNT] = {2, 5, 8, 11, 14, 17, 20, 23};

static void draw_table(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int i, c, kind = PT_KIND_KEYS, owner = -1;
    char id[16], b[8];
    const pt_table_t *tb = &s->table[ui->table_id];
    const pt_seq_track_t *tr = &seq->t[ui->track];
    for (i = 0; i < PT_INSTRUMENTS; i++) if (s->inst[i].table == ui->table_id && s->inst[i].used) { owner = i; break; }
    if (owner >= 0) kind = s->inst[owner].kind;
    hex2((uint8_t)ui->table_id, id);
    if (owner >= 0) { str_cat(id, " INST "); hex2((uint8_t)owner, b); str_cat(id, b); }
    title("TABLE", id, seq, ui);
    pt_text(0, GRID_Y - 8, "  N  V  FX1   FX2   FX3", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_TABLE_ROWS; i++) {
        int y = GRID_Y + i * 8;
        const pt_table_row_t *row = &tb->row[i];
        int play = seq->playing && tr->active && tr->tbl.on && tr->tbl.id == ui->table_id && tr->tbl.row == i;
        b[0] = (char)(i < 10 ? '0' + i : 'A' + i - 10); b[1] = 0;
        pt_text(0, y, b, i == ui->table_row ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        if (row->transpose == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2((uint8_t)(row->transpose - 0x80), b);
        cell(PT_CX(table_colx[0]), y, b, state_for(ui, i, PT_TC_TSP, ui->table_row, ui->table_col, play), row->transpose == PT_NONE);
        if (row->vol == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2(row->vol, b);
        cell(PT_CX(table_colx[1]), y, b, state_for(ui, i, PT_TC_VOL, ui->table_row, ui->table_col, play), row->vol == PT_NONE);
        for (c = 0; c < PT_FX_COLS; c++) {
            int col = PT_TC_FX1 + c * 2;
            pt_fx_name(row->fx[c], kind, b);
            cell(PT_CX(table_colx[col]), y, b, state_for(ui, i, col, ui->table_row, ui->table_col, play), row->fx[c] == 0);
            hex2(row->fxv[c], b);
            cell(PT_CX(table_colx[col + 1]), y, b, state_for(ui, i, col + 1, ui->table_row, ui->table_col, play), row->fx[c] == 0);
        }
    }
    {
        int x = PT_CX(28);
        pt_text(x, GRID_Y, "RUNS BESIDE THE NOTE", PT_C_TEXT, PT_C_NONE);
        pt_text(x, GRID_Y + 8, "N  TRANSPOSE, 80 = 0", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 16, "V  VOLUME, FE = FULL", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 24, "TIC XX  SPEED", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 32, "HOP XY  ROW Y, X TIMES", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 48, "B+LT/RT  NEXT TABLE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 56, "B+UP/DN  +/- 16", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 72, "00..7F  INSTRUMENTS", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 80, "80..FF  FREE (TBL/TBX)", PT_C_DIM, PT_C_NONE);
    }
    {
        char line[128];
        line[0] = 0;
        if (ui->table_col >= PT_TC_FX1) {
            int f = (ui->table_col - PT_TC_FX1) / 2;
            const pt_table_row_t *row = &tb->row[ui->table_row];
            if (row->fx[f]) { pt_fx_name(row->fx[f], kind, b); str_cat(line, b); str_cat(line, ": "); str_cat(line, pt_fx_help(row->fx[f])); }
            else str_cat(line, "A INSERTS A COMMAND, A+UP/DN STEPS THE LIST");
        } else str_cat(line, "A+DIR EDIT  A+B CUT  L1+B SELECT  L1+A PASTE");
        footer(ui, line);
    }
}

/* ------------------------------------------------------------- GROOVE */

static void draw_groove(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int i, sum = 0, n = 0;
    char id[8], b[8], line[40];
    const pt_groove_t *g = &s->groove_list[ui->groove_id];
    hex2((uint8_t)ui->groove_id, id);
    title("GROOVE", id, seq, ui);
    pt_text(0, GRID_Y - 8, "  TICKS", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_GROOVE_LEN; i++) {
        int y = GRID_Y + i * 8;
        int play = seq->playing && seq->t[ui->track].active && seq->t[ui->track].groove == ui->groove_id && ((seq->t[ui->track].gpos + PT_GROOVE_LEN - 1) % PT_GROOVE_LEN) == i;
        b[0] = (char)(i < 10 ? '0' + i : 'A' + i - 10); b[1] = 0;
        pt_text(0, y, b, i == ui->groove_row ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        if (g->ticks[i] == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else { hex2(g->ticks[i], b); if (n == i) { sum += g->ticks[i]; n++; } }
        cell(PT_CX(2), y, b, state_for(ui, i, 0, ui->groove_row, 0, play), g->ticks[i] == PT_NONE);
    }
    {
        int x = PT_CX(8);
        pt_text(x, GRID_Y, "24 TICKS PER BEAT, 6 PER 16TH", PT_C_TEXT, PT_C_NONE);
        pt_text(x, GRID_Y + 8, "06 06 = STRAIGHT", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 16, "07 05 = SWING, 08 04 = HARD", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 24, "04 04 04 = TRIPLETS", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 32, "00 SKIPS A STEP, -- LOOPS", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 48, "A+UP/DN  THIS +1, NEXT -1", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 56, "A+LT/RT  THIS ONLY", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 64, "B+LT/RT  PREV/NEXT GROOVE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 80, "GRV XX IN A PHRASE PICKS IT", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 88, "GGR XX FOR ALL TRACKS", PT_C_DIM, PT_C_NONE);
        line[0] = 0; str_cat(line, "SONG GROOVE "); hex2(s->groove, b); str_cat(line, b);
        pt_text(x, GRID_Y + 104, line, PT_C_TEXT, PT_C_NONE);
    }
    line[0] = 0; str_cat(line, "TICKS IN LOOP: "); dec_str(sum, b, 1); str_cat(line, b);
    str_cat(line, "  (96 = ONE BAR OF 16)");
    footer(ui, line);
}

/* -------------------------------------------------------------- SCENE */

static void draw_scene(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int i, c;
    char b[8];
    static const char fxl[PT_FX_THROW_COUNT] = {'S', 'T', 'U', 'R', 'D', 'L', 'H'};
    title("SCENE", "", seq, ui);
    pt_text(0, GRID_Y - 8, "   NAME        ROW MUTES    FX", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < 16; i++) {
        int sc = ui->scene_scroll + i, y = GRID_Y + i * 8;
        const pt_scene_t *scn;
        int cued;
        if (sc >= PT_SCENES) break;
        scn = &s->scene[sc];
        cued = seq->cue_scene == sc;
        hex2((uint8_t)sc, b);
        pt_text(0, y, b, sc == ui->scene_id ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        pt_text(PT_CX(3), y, scn->used && scn->name[0] ? scn->name : "--------", scn->used ? (cued && ui->blink ? PT_C_CUE : PT_C_TEXT) : PT_C_DIM, PT_C_NONE);
        hex2(scn->song_row, b);
        cell(PT_CX(15), y, b, state_for(ui, sc, 0, ui->scene_id, ui->scene_col, 0), !scn->used);
        for (c = 0; c < PT_TRACKS; c++) {
            int on = (scn->mute_mask >> c) & 1;
            int st = state_for(ui, sc, 1 + c, ui->scene_id, ui->scene_col, 0);
            b[0] = (char)(on ? '1' + c : '.'); b[1] = 0;
            if (st == ST_NORMAL) pt_text(PT_CX(19) + c * 6, y, b, on ? PT_C_RED : PT_C_DIM, PT_C_NONE);
            else cell(PT_CX(19) + c * 6, y, b, st, !on);
        }
        for (c = 0; c < PT_FX_THROW_COUNT; c++) {
            int on = (scn->fx_latch >> c) & 1;
            int st = state_for(ui, sc, 9 + c, ui->scene_id, ui->scene_col, 0);
            b[0] = on ? fxl[c] : '.'; b[1] = 0;
            if (st == ST_NORMAL) pt_text(PT_CX(28) + c * 6, y, b, on ? PT_C_CUE : PT_C_DIM, PT_C_NONE);
            else cell(PT_CX(28) + c * 6, y, b, st, !on);
        }
    }
    {
        int x = PT_CX(37);
        pt_text(x, GRID_Y, "A SCENE = A SONG", PT_C_TEXT, PT_C_NONE);
        pt_text(x, GRID_Y + 8, "ROW + MUTES + FX", PT_C_TEXT, PT_C_NONE);
        pt_text(x, GRID_Y + 24, "ROW  A+DIR", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 32, "MUTE A TOGGLES", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 40, "FX   A TOGGLES", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 56, "S SWEEP T TAPE", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 64, "U STUT  R REVERB", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 72, "D DELAY L LOWCUT", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 80, "H HIGHCUT", PT_C_DIM, PT_C_NONE);
        pt_text(x, GRID_Y + 96, "START CUES SCENE", PT_C_ACCENT, PT_C_NONE);
    }
    footer(ui, "A+DIR EDIT ROW  A TOGGLES MUTE / FX  START CUES");
}

/* ------------------------------------------------------------ PROJECT */

static void draw_project(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    static const char *labels[PT_PR_KIND0] = {"TEMPO", "TRANSPOSE", "GROOVE", "LIVE QUANTIZE", "NAME", "SAVE SLOT", "SAVE", "LOAD", "NEW", "DEMO"};
    char b[8], line[32];
    int i;
    title("PROJECT", s->name, seq, ui);
    for (i = 0; i < PT_PR_COUNT; i++) {
        int y = GRID_Y + i * 8, cur = ui->project_cursor == i;
        line[0] = 0;
        if (i < PT_PR_KIND0) pt_text(0, y, labels[i], PT_C_DIM, PT_C_NONE);
        else { line[0] = 'T'; line[1] = (char)('1' + i - PT_PR_KIND0); line[2] = 0; str_cat(line, " GROUP"); pt_text(0, y, line, PT_C_DIM, PT_C_NONE); line[0] = 0; }
        switch (i) {
        case PT_PR_TEMPO: dec_str(s->bpm, b, 3); str_cat(line, b); str_cat(line, " BPM"); break;
        case PT_PR_TRANSPOSE: dec_str(s->transpose, b, 1); if (s->transpose >= 0) str_cat(line, "+"); str_cat(line, b); break;
        case PT_PR_GROOVE: hex2(s->groove, b); str_cat(line, b); break;
        case PT_PR_QUANT: str_cat(line, s->live_quantize == PT_QUANT_BAR ? "BAR" : s->live_quantize == PT_QUANT_NOW ? "IMMEDIATE" : "CHAIN END"); break;
        case PT_PR_NAME: str_cat(line, s->name); break;
        case PT_PR_SLOT: dec_str(ui->save_slot, b, 1); str_cat(line, b); break;
        case PT_PR_SAVE: str_cat(line, "A TO SAVE"); break;
        case PT_PR_LOAD: str_cat(line, "A A TO LOAD"); break;
        case PT_PR_NEW: str_cat(line, "A A FOR A NEW SONG"); break;
        case PT_PR_DEMO: str_cat(line, ui->demo_pick ? "MIX CHECK" : "POCKET HOUSE"); str_cat(line, "  A A LOADS"); break;
        default: str_cat(line, pt_kind_name(s->track_kind[i - PT_PR_KIND0])); break;
        }
        if (i == PT_PR_NAME && cur) {
            int k;
            for (k = 0; k < PT_SONG_NAME_LEN - 1; k++) {
                char ch[2] = {s->name[k] ? s->name[k] : ' ', 0};
                cell(PT_CX(15) + k * 6, y, ch, k == ui->name_pos ? ST_CURSOR : ST_SEL, 0);
            }
        } else cell(PT_CX(15), y, line, cur ? ST_CURSOR : ST_NORMAL, 0);
    }
    pt_text(0, FOOT_Y - 40, pt_hal_diag_frame(), PT_C_DIM, PT_C_NONE); /* MAX, DROPS and where the frame's time goes */
    pt_text(0, FOOT_Y - 30, pt_app_ui_stats(), PT_C_DIM, PT_C_NONE);   /* worst screen draw and frame gap while playing */
    pt_text(0, FOOT_Y - 20, pt_hal_diag(), PT_C_DIM, PT_C_NONE);       /* CPU audio load and its parts */
    pt_text(0, FOOT_Y - 10, pt_hal_diag_synth(), PT_C_DIM, PT_C_NONE); /* the FPGA synth's own counters */
    pt_text(PT_CX(35), GRID_Y, "LIVE QUANTIZE:", PT_C_TEXT, PT_C_NONE);
    pt_text(PT_CX(35), GRID_Y + 8, "WHEN A CUE LANDS", PT_C_DIM, PT_C_NONE);
    pt_text(PT_CX(35), GRID_Y + 24, "GROUPS FEED THE", PT_C_DIM, PT_C_NONE);
    pt_text(PT_CX(35), GRID_Y + 32, "PERFORM MUTES", PT_C_DIM, PT_C_NONE);
    footer(ui, "A+DIR EDIT  A+B DEFAULT  L1+DOWN BACK TO SONG");
}

/* ------------------------------------------------------------ PERFORM */

static void big_box(int x, int y, int w, const char *txt, int on, uint8_t on_c)
{
    if (on) { pt_fill(x, y, w, 20, on_c); pt_text_big(x + (w - 12 * 3) / 2, y + 2, txt, PT_C_CURSOR_TXT, PT_C_NONE); }
    else { pt_rect(x, y, w, 20, PT_C_DIM); pt_text_big(x + (w - 12 * 3) / 2, y + 2, txt, PT_C_TEXT, PT_C_NONE); }
}

static void draw_perform(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    char b[8], line[24];
    int i, t, first;
    static const char *grp[PT_KIND_COUNT] = {"DRM", "BAS", "KEY", "SMP", "SYN", "MID"};
    static const char *thr[PT_FX_THROW_COUNT] = {"Y+A SWEEP", "Y+B TAPE", "Y+X STUTTER", "Y+UP REVERB", "Y+DN DELAY", "Y+LT LOWCUT", "Y+RT HIGHCUT"};

    /* top line: BPM and bar in big type */
    dec_str(seq->bpm, b, 3);
    pt_text_big(0, 0, b, PT_C_ACCENT, PT_C_NONE);
    pt_text_big(12 * 4, 0, "BPM", PT_C_DIM, PT_C_NONE);
    pt_text(PT_CX(16), 0, seq->playing ? "PLAYING" : "STOPPED", seq->playing ? PT_C_GREEN : PT_C_RED, PT_C_NONE);
    pt_text(PT_CX(16), 8, seq->ext_follow ? "EXT CLOCK" : "INT CLOCK", PT_C_DIM, PT_C_NONE);
    pt_text_big(PT_CX(27), 0, "BAR", PT_C_DIM, PT_C_NONE);
    dec_str((int)pt_seq_bar(seq) + 1, b, 3);
    pt_text_big(PT_CX(34), 0, b, PT_C_TEXT, PT_C_NONE);
    b[0] = '.'; b[1] = (char)('1' + pt_seq_beat(seq)); b[2] = 0;
    pt_text_big(PT_CX(40), 0, b, PT_C_ACCENT, PT_C_NONE);

    /* song grid, 12 rows around the cursor */
    first = ui->song_row - 5;
    if (first < 0) first = 0;
    if (first > PT_SONG_ROWS - 12) first = PT_SONG_ROWS - 12;
    track_header(20, seq, ui, PT_CX(3), 24);
    for (i = 0; i < 12; i++) {
        int row = first + i, y = 28 + i * 8;
        hex2((uint8_t)row, b);
        pt_text(0, y, b, row == ui->song_row ? PT_C_ACCENT : PT_C_DIM, PT_C_NONE);
        for (t = 0; t < PT_TRACKS; t++) {
            uint8_t c = s->song[row][t];
            int play = seq->playing && seq->t[t].active && seq->t[t].song_row == row;
            int cued = seq->t[t].cue_row == row;
            int st = (row == ui->song_row && t == ui->track) ? ST_CURSOR : play ? ST_PLAY : ST_NORMAL;
            if (c == PT_NONE) { b[0] = '-'; b[1] = '-'; b[2] = 0; } else hex2(c, b);
            if (cued && st != ST_CURSOR && ui->blink) pt_text(PT_CX(3) + t * 24, y, b, PT_C_CUE, PT_C_NONE);
            else cell(PT_CX(3) + t * 24, y, b, st, c == PT_NONE || pt_song_chain_empty(s, c));
        }
    }
    /* right panel: current row of the cursor track, cue, scene */
    {
        int x = 216;
        const pt_seq_track_t *tr = &seq->t[ui->track];
        pt_text(x, 20, "TRACK", PT_C_DIM, PT_C_NONE);
        b[0] = (char)('1' + ui->track); b[1] = 0;
        pt_text_big(x + 36, 20, b, PT_C_TEXT, PT_C_NONE);
        pt_text(x + 60, 20, pt_kind_short(s->track_kind[ui->track]), PT_C_DIM, PT_C_NONE);
        pt_text(x, 44, "NOW", PT_C_DIM, PT_C_NONE);
        if (tr->active) hex2(tr->song_row, b); else { b[0] = '-'; b[1] = '-'; b[2] = 0; }
        pt_text_big(x + 30, 40, b, PT_C_TEXT, PT_C_NONE);
        pt_text(x, 68, "CUE", PT_C_DIM, PT_C_NONE);
        if (tr->cue_row >= 0) { hex2((uint8_t)tr->cue_row, b); pt_text_big(x + 30, 64, b, ui->blink ? PT_C_CUE : PT_C_TEXT, PT_C_NONE); }
        else if (seq->cue_row_all >= 0) { hex2((uint8_t)seq->cue_row_all, b); pt_text_big(x + 30, 64, b, PT_C_CUE, PT_C_NONE); }
        else pt_text_big(x + 30, 64, "--", PT_C_DIM, PT_C_NONE);
        /* scene whose row is under the cursor */
        line[0] = 0;
        for (i = 0; i < PT_SCENES; i++) if (s->scene[i].used && s->scene[i].song_row == ui->song_row) { str_cat(line, s->scene[i].name); break; }
        pt_text(x, 90, "SCENE", PT_C_DIM, PT_C_NONE);
        if (line[0]) { line[8] = 0; pt_text_big(x, 100, line, PT_C_ACCENT, PT_C_NONE); }
        else pt_text(x, 100, "(NONE ON ROW)", PT_C_DIM, PT_C_NONE);
    }
    /* throws */
    pt_text(0, 126, "THROWS (HOLD Y)", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_FX_THROW_COUNT; i++) {
        int on = (ui->throws_sent >> i) & 1;
        int x = (i % 4) * 80, y = 134 + (i / 4) * 9;
        pt_text(x, y, thr[i], on ? PT_C_CURSOR_TXT : PT_C_TEXT, on ? PT_C_ACCENT : PT_C_NONE);
    }
    /* mute groups */
    pt_text(0, 156, "GROUPS: R1+UP DRM  DN BAS  LT KEY  RT SMP  A SYN  B MID  X ALL", PT_C_DIM, PT_C_NONE);
    for (i = 0; i < PT_KIND_COUNT; i++) {
        int muted = (ui->group_mask >> i) & 1;
        big_box(4 + i * 52, 166, 48, grp[i], muted, PT_C_RED);
    }
    /* track mutes line */
    line[0] = 0;
    for (t = 0; t < PT_TRACKS; t++) { b[0] = (char)(pt_seq_track_muted(seq, t) ? 'M' : seq->t[t].solo ? 'S' : '1' + t); b[1] = ' '; b[2] = 0; str_cat(line, b); }
    pt_text(0, 190, "TRACKS", PT_C_DIM, PT_C_NONE);
    pt_text(PT_CX(7), 190, line, PT_C_TEXT, PT_C_NONE);
    pt_text(PT_CX(25), 190, "B+L1 MUTE  B+START SOLO  B+L1+START", PT_C_DIM, PT_C_NONE);
    pt_text(0, 200, "START CUE TRACK  LEFT+START OR A CUE ROW  SEL+UP/DN SCENE", PT_C_DIM, PT_C_NONE);
    pt_text(0, 208, "LEAVE: L1+RIGHT OR SELECT+START", PT_C_DIM, PT_C_NONE);
    {
        char q[32];
        q[0] = 0; str_cat(q, "QUANTIZE: ");
        str_cat(q, s->live_quantize == PT_QUANT_BAR ? "NEXT BAR" : s->live_quantize == PT_QUANT_NOW ? "IMMEDIATE" : "CHAIN END");
        pt_text(0, 216, q, PT_C_CUE, PT_C_NONE);
    }
    footer(ui, 0);
}

/* ------------------------------------------------- SYNTH knob panel */
/* The INSTRUMENT view of a SYNTH instrument: a pixel art hardware synth front panel
 * (wood cheeks, the 128x32 display, page buttons, six pots with LED rings). Everything that never
 * changes (wood, header, bezel, buttons, knob bodies, hints) is drawn once into sn_bg and copied
 * in per frame; knob pointers and LED rings come from tables built with that cache, so a frame
 * is one copy plus a few hundred pixels and no trig. Layout: synthui/mock.py, coordinates 1:1. */

#define SN_LCD_X 96
#define SN_LCD_Y 40
#define SN_KNOB_X0 27
#define SN_KNOB_DX 53
#define SN_KNOB_Y 136
#define SN_KNOB_R 15
#define SN_RING 15          /* LED dots over 270 degrees */
#define SN_PTR_N (SN_KNOB_R - 1 - 4)

static uint8_t sn_bg[PT_W * PT_H];
static int sn_ready;
static int8_t sn_ring[SN_RING][2];                 /* LED dot centre offsets */
static uint8_t sn_lit[256];                        /* dots lit (index <= n) per value */
static int8_t sn_ptr[256][SN_PTR_N][2];            /* pointer pixels per value */

static const char *const sn_knob_label[PT_INST_PARAMS] = {
    "OSC1", "PW", "HYPER", "SPREAD", "OSC2", "O2 TUNE",
    "BALANCE", "SUB", "NOISE", "CUTOFF", "RES", "ENV AMT",
    "ATTACK", "DECAY", "SUSTAIN", "RELEASE"};
/* snd_synth_hw.c's knob_names, upper case for the display (ui/ links without snd/ in the tests) */
static const char *const sn_param_name[PT_INST_PARAMS] = {
    "OSC1 WAVE", "PULSE WIDTH", "HYPERSAW", "SPREAD", "OSC2 WAVE", "OSC2 TUNE",
    "BALANCE", "SUB", "NOISE", "CUTOFF", "RESONANCE", "FENV AMT",
    "ATTACK", "DECAY", "SUSTAIN", "RELEASE"};
static const char *const sn_page_btn[PT_SYN_PAGES] = {"OSC", "FILT", "AMP"};
static const char *const sn_page_name[PT_SYN_PAGES] = {"OSCILLATORS", "MIX + FILTER", "AMP ENVELOPE"};

static int sn_tw(const char *t) { return (int)strlen(t) * PT_FONT_W; }

static void sn_button(int x, int y, const char *label)
{
    pt_fill(x, y + 1, 26, 11, PT_C_SN_SHADOW);
    pt_fill(x, y, 26, 11, PT_C_SN_BTN);
    pt_fill(x, y, 26, 1, PT_C_SN_BTNHI);
    pt_fill(x + 11, y + 4, 4, 3, PT_C_SN_LEDOFF);
    pt_text(x + 13 - sn_tw(label) / 2, y + 14, label, PT_C_SN_BROWN, PT_C_NONE);
}

/* knob cap with its drop shadow; dim draws an empty slot's cap in panel colours */
static void sn_knob_body_c(uint8_t *fb, int cx, int cy, uint8_t body, uint8_t rim)
{
    int i, j, R = SN_KNOB_R;
    for (j = -R - 1; j < R + 3; j++)
        for (i = -R - 1; i < R + 3; i++)
            if ((i - 1) * (i - 1) + (j - 2) * (j - 2) <= R * R) fb[(cy + j) * PT_W + cx + i] = PT_C_SN_SHADOW;
    for (j = -R; j <= R; j++)
        for (i = -R; i <= R; i++) {
            int dd = i * i + j * j;
            if (dd > R * R) continue;
            fb[(cy + j) * PT_W + cx + i] = (dd > (R - 2) * (R - 2) || (i < -3 && j < -3 && dd < (R - 5) * (R - 5))) ? rim : body;
        }
}

static void sn_knob_body(uint8_t *fb, int cx, int cy, int dim)
{
    sn_knob_body_c(fb, cx, cy, dim ? PT_C_SN_CREAM2 : PT_C_SN_KNOB, dim ? PT_C_SN_CREAM3 : PT_C_SN_KNOBL);
}

/* Table building only (once): a float sine with no libm, since the Pocket's CPU has no double
 * unit and musl's sinf goes through soft doubles. Good to a few millionths. */
static float sn_sin(float x)
{
    const float pi = 3.14159265f, x2pi = 6.28318531f;
    float x2;
    int n = (int)(x / x2pi + (x >= 0.f ? 0.5f : -0.5f));
    x -= (float)n * x2pi;                               /* -pi .. pi */
    if (x > pi * 0.5f) x = pi - x;
    else if (x < -pi * 0.5f) x = -pi - x;               /* -pi/2 .. pi/2 */
    x2 = x * x;
    return x * (1.f + x2 * (-1.f / 6 + x2 * (1.f / 120 + x2 * (-1.f / 5040 + x2 * (1.f / 362880)))));
}

static int sn_round(float v) { return v >= 0.f ? (int)(v + 0.5f) : -(int)(-v + 0.5f); }

/* The Snow frame every cream page shares: wood cheeks top and bottom with screws, POCKET TRACKER
 * and the page name in big type, the rule under them. Draws into the current target. */
static void sn_frame(uint8_t *bg, const char *title)
{
    int i, j, k;
    static float colw[PT_W];
    pt_draw_begin(bg);
    pt_clear(PT_C_SN_CREAM);
    for (i = 0; i < PT_W; i++) colw[i] = (float)i * 0.045f + sn_sin((float)i * 0.013f) * 3.f;
    for (k = 0; k < 2; k++) {
        int y0 = k ? PT_H - 12 : 0;
        pt_fill(0, y0, PT_W, 12, PT_C_SN_WOOD);
        for (j = 0; j < 12; j++)
            for (i = 0; i < PT_W; i++) {
                float g = sn_sin(colw[i] + (float)j * 0.9f);
                if (g > 0.82f) bg[(y0 + j) * PT_W + i] = PT_C_SN_WOODL;
                else if (g < -0.86f) bg[(y0 + j) * PT_W + i] = PT_C_SN_WOODD;
            }
        pt_fill(0, y0, PT_W, 1, PT_C_SN_WOODD);
        pt_fill(0, y0 + 11, PT_W, 1, PT_C_SN_WOODD);
    }
    for (k = 0; k < 4; k++) {
        int x = (k & 1) ? PT_W - 8 : 6, y = (k & 2) ? PT_H - 8 : 4;
        pt_fill(x, y, 3, 3, PT_C_SN_SCREW);
        bg[(y + 1) * PT_W + x + 1] = PT_C_SN_SCREWD;
    }
    pt_text(8, 17, "POCKET TRACKER", PT_C_SN_BROWNL, PT_C_NONE);
    pt_text_big(PT_W - 8 - sn_tw(title) * 2, 15, title, PT_C_SN_BROWN, PT_C_NONE);
    pt_fill(8, 33, PT_W - 16, 1, PT_C_SN_CREAM3);
}

/* The knob tables every page shares (built once). */
static void sn_tables(void)
{
    const float deg = 0.017453293f, quarter = 1.57079633f;
    static int done;
    int k, v, d;
    if (done) return;
    done = 1;
    /* geometry: LED dots every 270/14 degrees from 225 (lower left) clockwise, pointer
     * pixels 4..13 out from the centre, lit dots = value scaled to 0..14 */
    for (d = 0; d < SN_RING; d++) {
        float a = (225.f - 270.f * (float)d / (SN_RING - 1)) * deg;
        sn_ring[d][0] = (int8_t)sn_round(sn_sin(a + quarter) * (SN_KNOB_R + 6));
        sn_ring[d][1] = (int8_t)-sn_round(sn_sin(a) * (SN_KNOB_R + 6));
    }
    for (v = 0; v < 256; v++) {
        float a = (225.f - 270.f * (float)v / 255.f) * deg, ca = sn_sin(a + quarter), sa = sn_sin(a);
        sn_lit[v] = (uint8_t)((v * (SN_RING - 1) * 2 + 255) / 510);
        for (k = 0; k < SN_PTR_N; k++) {
            sn_ptr[v][k][0] = (int8_t)sn_round(ca * (float)(k + 4));
            sn_ptr[v][k][1] = (int8_t)-sn_round(sa * (float)(k + 4));
        }
    }
}

static void sn_build(void)
{
    int k;
    sn_tables();
    sn_frame(sn_bg, "SNOW");
    /* the display and its bezel */
    pt_fill(SN_LCD_X - 4, SN_LCD_Y - 4, 136, 40, PT_C_SN_SHADOW);
    pt_fill(SN_LCD_X - 3, SN_LCD_Y - 3, 134, 38, PT_C_SN_BEZEL);
    pt_fill(SN_LCD_X, SN_LCD_Y, 128, 32, PT_C_SN_LCD);
    /* page buttons left, patch buttons right (LEDs lit per frame) */
    for (k = 0; k < 3; k++) sn_button(10 + k * 28, 38, sn_page_btn[k]);
    sn_button(232, 38, "PRG-");
    sn_button(260, 38, "PRG+");
    sn_button(288, 38, "LIST");
    /* section bar, knob bodies, footer */
    pt_fill(8, 86, PT_W - 16, 10, PT_C_SN_CREAM2);
    for (k = 0; k < PT_SYN_KNOBS; k++) sn_knob_body(sn_bg, SN_KNOB_X0 + k * SN_KNOB_DX, SN_KNOB_Y, 0);
    pt_fill(8, 190, PT_W - 16, 1, PT_C_SN_CREAM3);
    pt_text(10, 196, "DPAD PICK  A+DIR TURN  UP DN PAGE", PT_C_SN_BROWNL, PT_C_NONE);
    pt_text(10, 207, "B LIST  A+START PREVIEW  B+LT RT PRG", PT_C_SN_BROWNL, PT_C_NONE);
    sn_ready = 1;
}

static void dec3(int v, char *o) { o[0] = (char)('0' + v / 100 % 10); o[1] = (char)('0' + v / 10 % 10); o[2] = (char)('0' + v % 10); o[3] = 0; }

static void draw_synth_panel(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *s)
{
    const pt_instrument_t *in = &s->inst[ui->inst_id];
    int sel = ui->inst_cursor - PT_IC_PARAM0, page, k, d;
    char line[32], b[8];
    if (sel < 0 || sel >= PT_INST_PARAMS) sel = 0;
    page = sel / PT_SYN_KNOBS;
    if (!sn_ready) sn_build();
    pt_draw_begin(fb);
    memcpy(fb, sn_bg, sizeof sn_bg);

    /* display: A006 LEAD / CUTOFF  092 / value bar */
    line[0] = 'A'; dec3(ui->inst_id, line + 1); line[4] = ' '; line[5] = 0;
    str_cat(line, in->name);
    pt_text(SN_LCD_X + 3, SN_LCD_Y + 3, line, PT_C_SN_LCDT, PT_C_NONE);
    pt_text(SN_LCD_X + 3, SN_LCD_Y + 13, sn_param_name[sel], PT_C_SN_LCDD, PT_C_NONE);
    dec3(in->param[sel], b);
    pt_text(SN_LCD_X + 3 + sn_tw(sn_param_name[sel]) + 12, SN_LCD_Y + 13, b, PT_C_SN_LCDT, PT_C_NONE);
    pt_fill(SN_LCD_X + 3, SN_LCD_Y + 24, 122, 4, PT_C_SN_LCDD);
    pt_fill(SN_LCD_X + 3, SN_LCD_Y + 24, 122 * in->param[sel] / 255, 4, PT_C_SN_LCDT);

    /* LEDs: the page, and PRG- / PRG+ while their combo (B + LEFT / RIGHT) is held */
    pt_fill(10 + page * 28 + 11, 38 + 4, 4, 3, PT_C_WHITE);
    if ((ui->held & PT_K_OPTION) && (ui->held & PT_K_LEFT)) pt_fill(232 + 11, 42, 4, 3, PT_C_WHITE);
    if ((ui->held & PT_K_OPTION) && (ui->held & PT_K_RIGHT)) pt_fill(260 + 11, 42, 4, 3, PT_C_WHITE);

    /* section bar */
    pt_text(12, 87, sn_page_name[page], PT_C_SN_BROWN, PT_C_NONE);
    line[0] = 0; str_cat(line, "PAGE "); b[0] = (char)('1' + page); b[1] = '/'; b[2] = (char)('0' + PT_SYN_PAGES); b[3] = 0; str_cat(line, b);
    pt_text(PT_W - 12 - sn_tw(line), 87, line, PT_C_SN_BROWNL, PT_C_NONE);

    /* knobs */
    for (k = 0; k < PT_SYN_KNOBS; k++) {
        int p = page * PT_SYN_KNOBS + k, cx = SN_KNOB_X0 + k * SN_KNOB_DX, cy = SN_KNOB_Y, v, n, tw;
        if (p >= PT_INST_PARAMS) { sn_knob_body(fb, cx, cy, 1); continue; }
        v = in->param[p];
        n = sn_lit[v];
        for (d = 0; d < SN_RING; d++) {
            int x = cx + sn_ring[d][0], y = cy + sn_ring[d][1];
            uint8_t *q = fb + (y - 1) * PT_W + x - 1;
            uint8_t c = d <= n ? PT_C_WHITE : PT_C_SN_LEDOFF;
            q[0] = c; q[1] = c; q[PT_W] = c; q[PT_W + 1] = c;
            if (d <= n) q[2 * PT_W] = PT_C_SN_SHADOW;
        }
        for (d = 0; d < SN_PTR_N; d++) fb[(cy + sn_ptr[v][d][1]) * PT_W + cx + sn_ptr[v][d][0]] = PT_C_WHITE;
        tw = sn_tw(sn_knob_label[p]);
        pt_text(cx - tw / 2, cy + SN_KNOB_R + 10, sn_knob_label[p], PT_C_SN_BROWN, PT_C_NONE);
        if (p == sel) pt_fill(cx - tw / 2 - 2, cy + SN_KNOB_R + 19, tw + 3, 1, PT_C_SN_BROWN);
    }
    if (ui->msg[0]) pt_text(10, 217, ui->msg, PT_C_SN_BROWN, PT_C_NONE);
}

/* -------------------------------------------------------------- DRUMS */
/* The INSTRUMENT view of a DRUM instrument as a drum machine (synthui/mock2.py, 1:1): the nine
 * pads (the lit one is the drum on screen), sixteen 808 coloured step buttons for the current
 * phrase (lit LED: this drum hits there, pale: another note sits there), the play head under the
 * step that plays, and five knobs. Static parts in dr_bg; dr remembers the play head, the status
 * line and the knob values, so while playing a frame redraws only those that moved. */

#define DR_PAD_X(k) (10 + (k) * 34)
#define DR_STEP_X(i) (10 + (i) * 19 + (i) / 4)
#define DR_KNOB_X(k) (34 + (k) * 63)
#define DR_KNOB_Y 140

static uint8_t dr_bg[PT_W * PT_H];
static int dr_ready;
static struct { int play, knob[PT_DRUM_KNOBS]; char head[PT_MSG_LEN]; } dr;
static const char *const dr_knob_label[PT_DRUM_KNOBS] = {"TUNE", "DECAY", "TONE", "LEVEL", "SEND"};

/* A pot: LED ring, pointer. With bg it first restores the knob's box from the page's cache (a
 * value moved); without, the frame was just copied from it. */
static void pk_knob(uint8_t *fb, const uint8_t *bg, int cx, int cy, int v, uint8_t on, uint8_t off)
{
    int d, n = sn_lit[v], R = SN_KNOB_R;
    if (bg) {
        int y;
        for (y = cy - R - 8; y <= cy + R + 4; y++) memcpy(fb + y * PT_W + cx - R - 8, bg + y * PT_W + cx - R - 8, 2 * R + 17);
    }
    for (d = 0; d < SN_RING; d++) {
        uint8_t *q = fb + (cy + sn_ring[d][1] - 1) * PT_W + cx + sn_ring[d][0] - 1;
        uint8_t c = d <= n ? on : off;
        q[0] = c; q[1] = c; q[PT_W] = c; q[PT_W + 1] = c;
    }
    for (d = 0; d < SN_PTR_N; d++) fb[(cy + sn_ptr[v][d][1]) * PT_W + cx + sn_ptr[v][d][0]] = PT_C_WHITE;
}

static void dr_build(void)
{
    static const uint8_t group[4] = {PT_C_SN_G1, PT_C_SN_G2, PT_C_SN_G3, PT_C_SN_G4};
    int k;
    char b[4];
    sn_tables();
    sn_frame(dr_bg, "DRUMS");
    pt_fill(8, 37, PT_W - 16, 10, PT_C_SN_CREAM2);
    for (k = 0; k < PT_DRUM_PADS; k++) {
        int x = DR_PAD_X(k);
        const char *nm = pt_drum_pad_name(k);
        pt_fill(x, 52, 30, 16, PT_C_SN_SHADOW);
        pt_fill(x, 51, 30, 15, PT_C_SN_BTN);
        pt_text(x + 15 - sn_tw(nm) / 2, 55, nm, PT_C_SN_BROWN, PT_C_NONE);
    }
    for (k = 0; k < PT_STEPS; k++) {
        int x = DR_STEP_X(k);
        pt_fill(x, 79, 16, 22, PT_C_SN_SHADOW);
        pt_fill(x, 78, 16, 21, group[k / 4]);
        pt_fill(x + 6, 82, 4, 3, PT_C_SN_LEDDK);
        b[0] = 0; dec_str(k + 1, b, 1);
        pt_text(x + 8 - sn_tw(b) / 2, 88, b, PT_C_SN_BROWN, PT_C_NONE);
    }
    for (k = 0; k < PT_DRUM_KNOBS; k++) {
        sn_knob_body(dr_bg, DR_KNOB_X(k), DR_KNOB_Y, 0);
        pt_text(DR_KNOB_X(k) - sn_tw(dr_knob_label[k]) / 2, DR_KNOB_Y + SN_KNOB_R + 9, dr_knob_label[k], PT_C_SN_BROWN, PT_C_NONE);
    }
    pt_text(10, 206, "A ON STEP: HIT ON/OFF  L R PICK DRUM", PT_C_SN_BROWNL, PT_C_NONE);
    pt_text(10, 217, "A+DIR ON KNOB: TURN   B LIST", PT_C_SN_BROWNL, PT_C_NONE);
    dr_ready = 1;
}

/* the knob values on screen: the instrument's, or the stock ones for a pad with none yet */
static int dr_knob_value(const pt_ui_t *ui, const pt_song_t *s, int k)
{
    int p = pt_drum_knob_param[k];
    if (ui->drum_pad >= 0) return pt_inst_param_default(PT_KIND_DRUM, ui->drum_pad, p);
    return s->inst[ui->inst_id].param[p];
}

/* the step a track playing this phrase is on (the current track first), -1 when none is */
static int dr_play_step(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int t, home = pt_kit_home(s, ui, pt_drum_shown_pad(ui, s));
    if (!seq->playing) return -1;
    if (home >= 0 && seq->t[home].active) return seq->t[home].row;
    if (seq->t[ui->track].active && seq->t[ui->track].phrase == ui->phrase_id) return seq->t[ui->track].row;
    for (t = 0; t < PT_TRACKS; t++) if (seq->t[t].active && seq->t[t].phrase == ui->phrase_id) return seq->t[t].row;
    return -1;
}

static void dr_live(uint8_t *fb_live, const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    char line[PT_MSG_LEN], b[8];
    int k, play = dr_play_step(ui, s, seq), home;
    line[0] = 0;
    if (ui->msg[0]) str_cat(line, ui->msg);
    else {
        home = pt_kit_home(s, ui, pt_drum_shown_pad(ui, s));
        str_cat(line, pt_drum_pad_name(pt_drum_shown_pad(ui, s)));
        str_cat(line, "  ROW ");
        hex2((uint8_t)ui->song_row, b); str_cat(line, b);
        if (home >= 0) { str_cat(line, " T"); dec_str(home + 1, b, 1); str_cat(line, b); }
        if (play >= 0) { str_cat(line, "   PLAYING STEP "); if (play < 9) str_cat(line, "0"); dec_str(play + 1, b, 1); str_cat(line, b); }
        else str_cat(line, seq->playing ? "   NOT PLAYING" : "   STOPPED");
    }
    if (strcmp(line, dr.head)) {
        pt_fill(8, 37, PT_W - 16, 10, PT_C_SN_CREAM2);
        pt_text(12, 38, line, PT_C_SN_BROWN, PT_C_NONE);
        str_copy_n(dr.head, line, PT_MSG_LEN);
    }
    if (play != dr.play) {
        if (dr.play >= 0) pt_fill(DR_STEP_X(dr.play), 101, 16, 2, PT_C_SN_CREAM);
        if (play >= 0) pt_fill(DR_STEP_X(play), 101, 16, 2, PT_C_SN_BROWN);
        dr.play = play;
    }
    for (k = 0; k < PT_DRUM_KNOBS; k++) {
        int v = dr_knob_value(ui, s, k);
        if (v != dr.knob[k]) { pk_knob(fb_live, dr_bg, DR_KNOB_X(k), DR_KNOB_Y, v, PT_C_WHITE, PT_C_SN_LEDOFF); dr.knob[k] = v; }
    }
}

static void draw_drums(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    uint8_t st[PT_STEPS];
    int k, pad = pt_drum_shown_pad(ui, s);
    if (!dr_ready) dr_build();
    pt_draw_begin(fb);
    memcpy(fb, dr_bg, sizeof dr_bg);
    {
        int x = DR_PAD_X(pad);
        const char *nm = pt_drum_pad_name(pad);
        pt_fill(x, 51, 30, 15, PT_C_SN_BROWN);
        pt_text(x + 15 - sn_tw(nm) / 2, 55, nm, PT_C_SN_CREAM, PT_C_NONE);
        if (ui->drum_row == PT_DR_PADS) pt_fill(x, 70, 30, 1, PT_C_SN_BROWN);
    }
    pt_drum_kit_steps(s, ui, pad, st);
    for (k = 0; k < PT_STEPS; k++)
        if (st[k]) pt_fill(DR_STEP_X(k) + 6, 82, 4, 3, st[k] == 1 ? PT_C_WHITE : PT_C_SN_LEDOFF);
    if (ui->drum_row == PT_DR_STEPS) pt_rect(DR_STEP_X(ui->drum_step) - 1, 77, 18, 24, PT_C_SN_BROWN);
    for (k = 0; k < PT_DRUM_KNOBS; k++) {
        dr.knob[k] = dr_knob_value(ui, s, k);
        pk_knob(fb, 0, DR_KNOB_X(k), DR_KNOB_Y, dr.knob[k], PT_C_WHITE, PT_C_SN_LEDOFF);
    }
    if (ui->drum_row == PT_DR_KNOBS) {
        int tw = sn_tw(dr_knob_label[ui->drum_knob]);
        pt_fill(DR_KNOB_X(ui->drum_knob) - tw / 2 - 2, DR_KNOB_Y + SN_KNOB_R + 18, tw + 3, 1, PT_C_SN_BROWN);
    }
    dr.play = -1; dr.head[0] = 0;
    dr_live(fb, ui, s, seq);
}

/* --------------------------------------------------------------- BASS */
/* The INSTRUMENT view of a BASS instrument as a silver acid box (synthui/mock2.py, 1:1): the
 * wave switch (SAW / SQR), SUB, GLIDE, six knobs with orange rings (snd_bass.h: cutoff, res, env,
 * decay, drive, level) and a four octave keyboard (C1..C7) that lights the notes the bass's
 * tracks are playing. Static parts in bs_bg; bs remembers the knob values and the lit keys, so
 * while playing a frame redraws only the keyboard when a note changes. */

#define BS_KNOB_X(k) (27 + (k) * 53)
#define BS_KNOB_Y 110
#define BS_KX 10
#define BS_KY 158
#define BS_KEYS_LO 24                 /* C1: white key 0 */
#define BS_KEYS_HI 96                 /* C7: white key 42 */
#define BS_LIT 8

static uint8_t bs_bg[PT_W * PT_H];
static int bs_ready;
static struct { int val[PT_BASS_ITEMS]; uint8_t lit[BS_LIT]; int nlit; } bs;
static const char *const bs_knob_label[6] = {"CUTOFF", "RESO", "ENVMOD", "DECAY", "DRIVE", "LEVEL"};
static const char *const bs_sw_label[PT_BASS_SWITCHES] = {"WAVE", "SUB", "GLIDE"};
static const int bs_sw_x[PT_BASS_SWITCHES] = {14, 140, 214};

static void bs_button(int x, const char *t, int on)
{
    pt_fill(x, 43, 30, 13, PT_C_BS_SIL3);
    pt_fill(x, 42, 30, 13, on ? PT_C_BS_INK : PT_C_BS_SIL2);
    pt_text(x + 15 - sn_tw(t) / 2, 45, t, on ? PT_C_BS_SIL : PT_C_BS_INK, PT_C_NONE);
}

static void bs_build(void)
{
    int k;
    sn_tables();
    pt_draw_begin(bs_bg);
    pt_clear(PT_C_BS_SIL);
    pt_fill(0, 0, PT_W, 12, PT_C_BS_INK);
    pt_fill(0, PT_H - 12, PT_W, 12, PT_C_BS_INK);
    pt_text(8, 17, "POCKET TRACKER", PT_C_BS_GREY, PT_C_NONE);
    pt_text_big(PT_W - 8 - 48, 15, "BASS", PT_C_BS_INK, PT_C_NONE);
    pt_text(PT_W - 8 - 48 - sn_tw("ACID LINE") - 6, 22, "ACID LINE", PT_C_BS_ORANGE, PT_C_NONE);
    pt_fill(8, 33, PT_W - 16, 1, PT_C_BS_SIL3);
    for (k = 0; k < PT_BASS_SWITCHES; k++) pt_text(bs_sw_x[k], 46, bs_sw_label[k], PT_C_BS_INK, PT_C_NONE);
    for (k = 0; k < 6; k++) {
        sn_knob_body_c(bs_bg, BS_KNOB_X(k), BS_KNOB_Y, PT_C_BS_INK, PT_C_BS_INKL);
        pt_text(BS_KNOB_X(k) - sn_tw(bs_knob_label[k]) / 2, BS_KNOB_Y + SN_KNOB_R + 9, bs_knob_label[k], PT_C_BS_INK, PT_C_NONE);
    }
    for (k = 0; k < 43; k++) pt_fill(BS_KX + k * 7, BS_KY, 6, 30, PT_C_BS_KEY);
    for (k = 0; k < 42; k++) if (k % 7 != 2 && k % 7 != 6) pt_fill(BS_KX + k * 7 + 4, BS_KY, 5, 18, PT_C_BS_INK);
    pt_text(10, 200, "DPAD PICK  A+DIR TURN  A FLIPS", PT_C_BS_HINT, PT_C_NONE);
    pt_text(10, 211, "A+START PLAY  B LIST", PT_C_BS_HINT, PT_C_NONE);
    bs_ready = 1;
}

/* the switch row from its values: SAW below 60 else SQR, SUB on above 00, GLIDE 1 or 2 lights */
static void bs_switches(uint8_t *fb, int wave, int sub, int glide)
{
    int y;
    for (y = 40; y < 57; y++) memcpy(fb + y * PT_W + 48, bs_bg + y * PT_W + 48, 90);
    for (y = 40; y < 57; y++) memcpy(fb + y * PT_W + 164, bs_bg + y * PT_W + 164, 34);
    bs_button(50, "SAW", wave < 0x60);
    bs_button(86, "SQR", wave >= 0x60);
    bs_button(166, sub ? "ON" : "OFF", sub != 0);
    pt_fill(250, 42, 8, 13, glide ? PT_C_BS_ORANGE : PT_C_BS_SIL2);
    pt_fill(260, 42, 8, 13, glide >= 0x80 ? PT_C_BS_ORANGE : PT_C_BS_SIL2);
}

/* one key lit: white keys in their lower part, black keys in theirs */
static void bs_key(int note, uint8_t c)
{
    static const int8_t white[12] = {0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6};
    static const int8_t black[12] = {-1, 0, -1, 1, -1, -1, 3, -1, 4, -1, 5, -1};
    int o, pc;
    if (note < BS_KEYS_LO || note > BS_KEYS_HI) return;
    o = (note - BS_KEYS_LO) / 12; pc = (note - BS_KEYS_LO) % 12;
    if (white[pc] >= 0) pt_fill(BS_KX + (o * 7 + white[pc]) * 7, BS_KY + 20, 6, 10, c);
    else pt_fill(BS_KX + (o * 7 + black[pc]) * 7 + 4, BS_KY + 10, 5, 8, c);
}

static void bs_live(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    const pt_instrument_t *in = &s->inst[ui->inst_id];
    uint8_t lit[BS_LIT];
    int k, n = 0, same, sw = 0;
    for (k = 0; k < PT_BASS_ITEMS; k++) {
        int v = in->param[pt_bass_item_param[k]];
        if (v == bs.val[k]) continue;
        bs.val[k] = v;
        if (k < PT_BASS_SWITCHES) sw = 1;
        else pk_knob(fb, bs_bg, BS_KNOB_X(k - PT_BASS_SWITCHES), BS_KNOB_Y, v, PT_C_BS_ORANGE, PT_C_BS_SIL3);
    }
    if (sw) bs_switches(fb, bs.val[0], bs.val[1], bs.val[2]);
    /* the notes the tracks playing this bass hold */
    for (k = 0; k < PT_TRACKS; k++)
        if (seq->t[k].inst == ui->inst_id && seq->t[k].note != PT_NONE && n < BS_LIT) lit[n++] = seq->t[k].note;
    same = n == bs.nlit;
    for (k = 0; same && k < n; k++) same = lit[k] == bs.lit[k];
    if (!same) {
        int y;
        for (y = BS_KY; y < BS_KY + 30; y++) memcpy(fb + y * PT_W + BS_KX, bs_bg + y * PT_W + BS_KX, 43 * 7);
        for (k = 0; k < n; k++) bs_key(lit[k], PT_C_BS_ORANGE);
        memcpy(bs.lit, lit, sizeof lit);
        bs.nlit = n;
    }
}

static void draw_bass(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int k, it = ui->bass_item;
    if (!bs_ready) bs_build();
    pt_draw_begin(fb);
    memcpy(fb, bs_bg, sizeof bs_bg);
    for (k = 0; k < PT_BASS_ITEMS; k++) bs.val[k] = -1;
    bs.nlit = 0;
    bs_live(fb, ui, s, seq);
    if (it >= 0 && it < PT_BASS_SWITCHES) {
        int tw = sn_tw(bs_sw_label[it]);
        pt_fill(bs_sw_x[it] - 2, 56, tw + 3, 1, PT_C_BS_INK);
    } else if (it < PT_BASS_ITEMS) {
        const char *l = bs_knob_label[it - PT_BASS_SWITCHES];
        int tw = sn_tw(l), x = BS_KNOB_X(it - PT_BASS_SWITCHES);
        pt_fill(x - tw / 2 - 2, BS_KNOB_Y + SN_KNOB_R + 18, tw + 3, 1, PT_C_BS_INK);
    }
    if (ui->msg[0]) pt_text(10, 190, ui->msg, PT_C_BS_INK, PT_C_NONE);
}

/* -------------------------------------------------------------- MIXER */
/* One strip per track in the Snow look (synthui/mock2.py, coordinates 1:1): a 14 LED meter, the
 * fader (the song's track_vol, E0 = unity), M and S buttons with LEDs, the track's name. The
 * static parts are cached in mx_bg; mx remembers what the screen shows, so while playing a frame
 * only touches the meter LEDs that changed, a fader a VT command moved, a mute LED and the status
 * line (pt_screens_live). */

#define MX_X(k) (10 + (k) * 34)
#define MX_LEDS 14

static uint8_t mx_bg[PT_W * PT_H];
static int mx_ready;
static float mx_thr[MX_LEDS];      /* LED i lights at this level: 3 dB apart, the top one at 0 dB */
static struct {
    int lit[PT_TRACKS], vol[PT_TRACKS], ms[PT_TRACKS], sel;
    char head[PT_MSG_LEN];
} mx;

static void mx_led(int k, int i, int on)
{
    pt_fill(MX_X(k) + 2, 170 - i * 8, 5, 5, !on ? PT_C_SN_LEDOFF : i < 10 ? PT_C_WHITE : PT_C_SN_AMBER);
}

/* the strip's still parts over its background (cream, or the selected strip's darker cream) */
static void mx_strip_static(int k)
{
    int x = MX_X(k), i, j;
    for (i = 0; i < MX_LEDS; i++) mx_led(k, i, 0);
    pt_fill(x + 17, 62, 3, 112, PT_C_SN_CREAM3);
    pt_fill(x + 18, 62, 1, 112, PT_C_SN_SHADOW);
    for (j = 0; j < 2; j++) {
        int bx = x + j * 15;
        pt_fill(bx, 178, 13, 11, PT_C_SN_BTN);
        pt_fill(bx, 189, 13, 1, PT_C_SN_SHADOW);
        pt_text(bx + 4, 180, j ? "S" : "M", PT_C_SN_BROWN, PT_C_NONE);
        pt_fill(bx + 5, 176, 3, 2, PT_C_SN_LEDOFF);
    }
}

static void mx_build(void)
{
    int k;
    float t = 1.f;
    for (k = MX_LEDS - 1; k >= 0; k--) { mx_thr[k] = t; t *= 0.70794578f; }
    sn_frame(mx_bg, "MIXER");
    pt_fill(8, 37, PT_W - 16, 10, PT_C_SN_CREAM2);
    for (k = 0; k < PT_TRACKS; k++) mx_strip_static(k);
    pt_text(10, 208, "DPAD PICK  A+UP/DN FADER", PT_C_SN_BROWNL, PT_C_NONE);
    pt_text(10, 219, "A+B MUTE  B+A SOLO  SELECT BACK", PT_C_SN_BROWNL, PT_C_NONE);
    mx_ready = 1;
}

/* The fader column: cleared to the strip's background, the slot, the cap; the S LED sits in it. */
static void mx_fader(int k, int v)
{
    int x = MX_X(k), fy = 170 - v * 104 / 255;
    pt_fill(x + 10, 59, 17, 119, k == mx.sel ? PT_C_SN_CREAM2 : PT_C_SN_CREAM);
    pt_fill(x + 17, 62, 3, 112, PT_C_SN_CREAM3);
    pt_fill(x + 18, 62, 1, 112, PT_C_SN_SHADOW);
    pt_fill(x + 11, fy - 1, 15, 9, PT_C_SN_SHADOW);
    pt_fill(x + 10, fy - 3, 15, 9, PT_C_SN_KNOB);
    pt_fill(x + 10, fy + 1, 15, 1, PT_C_WHITE);
}

/* A track's name: the first instrument its chains play (from the song cursor down, then from the
 * top), else its group. Five letters, like a mixer strip's scribble strip. */
static void mx_name(const pt_ui_t *ui, const pt_song_t *s, int t, char *out)
{
    int n, r, i, k, chains = 0;
    const char *name = pt_kind_name(s->track_kind[t]);
    for (n = 0; n < PT_SONG_ROWS && chains < 4; n++) {
        uint8_t c;
        r = (ui->song_row + n) % PT_SONG_ROWS;
        c = s->song[r][t];
        if (c == PT_NONE) continue;
        chains++;
        for (i = 0; i < PT_CHAIN_LEN && s->chain[c].phrase[i] != PT_NONE; i++)
            for (k = 0; k < PT_STEPS; k++) {
                uint8_t in = s->phrase[s->chain[c].phrase[i]].step[k].inst;
                if (in != PT_NONE && s->inst[in].used && s->inst[in].name[0]) { name = s->inst[in].name; goto found; }
            }
    }
found:
    for (i = 0; i < 5 && name[i] && name[i] != ' '; i++) out[i] = name[i];
    out[i] = 0;
}

static void mx_live(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    char line[PT_MSG_LEN], b[8];
    int k, i;
    /* status line, or the message while one is up */
    if (ui->msg[0]) { line[0] = 0; str_cat(line, ui->msg); }
    else {
        line[0] = 0;
        str_cat(line, seq->playing ? "LEVELS   PLAYING  " : "LEVELS   STOPPED  ");
        dec_str(seq->bpm, b, 3); str_cat(line, b);
        str_cat(line, " BPM   BAR ");
        i = (int)pt_seq_bar(seq) + 1;
        if (i < 10) str_cat(line, "0");
        dec_str(i, b, 1); str_cat(line, b);
    }
    if (strcmp(line, mx.head)) {
        pt_fill(8, 37, PT_W - 16, 10, PT_C_SN_CREAM2);
        pt_text(12, 38, line, PT_C_SN_BROWN, PT_C_NONE);
        str_copy_n(mx.head, line, PT_MSG_LEN);
    }
    for (k = 0; k < PT_TRACKS; k++) {
        const pt_seq_track_t *tr = &seq->t[k];
        float lv = pt_snd_track_level(k);
        int n = 0, ms = (tr->mute ? 1 : 0) | (tr->solo ? 2 : 0), v = s->track_vol[k];
        if (v != mx.vol[k]) { mx_fader(k, v); mx.vol[k] = v; mx.ms[k] = -1; }
        if (ms != mx.ms[k]) {
            pt_fill(MX_X(k) + 5, 176, 3, 2, (ms & 1) ? PT_C_SN_REDLED : PT_C_SN_LEDOFF);
            pt_fill(MX_X(k) + 20, 176, 3, 2, (ms & 2) ? PT_C_WHITE : PT_C_SN_LEDOFF);
            mx.ms[k] = ms;
        }
        while (n < MX_LEDS && lv >= mx_thr[n]) n++;
        if (pt_seq_track_muted(seq, k)) n = 0;
        if (n > mx.lit[k]) for (i = mx.lit[k]; i < n; i++) mx_led(k, i, 1);
        else for (i = n; i < mx.lit[k]; i++) mx_led(k, i, 0);
        mx.lit[k] = n;
    }
}

static void draw_mixer(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    int k, sel = ui->track;
    char nm[8];
    if (!mx_ready) mx_build();
    pt_draw_begin(fb);
    memcpy(fb, mx_bg, sizeof mx_bg);
    mx.sel = sel;
    pt_fill(MX_X(sel) - 2, 50, 32, 152, PT_C_SN_CREAM2);
    mx_strip_static(sel);
    for (k = 0; k < PT_TRACKS; k++) {
        int x = MX_X(k), tw;
        mx_name(ui, s, k, nm);
        tw = sn_tw(nm);
        pt_text(x + 14 - tw / 2, 192, nm, PT_C_SN_BROWN, PT_C_NONE);
        if (k == sel) pt_fill(x + 14 - tw / 2 - 1, 200, tw + 2, 1, PT_C_SN_BROWN);
        mx.lit[k] = 0; mx.vol[k] = -1; mx.ms[k] = -1;
    }
    mx.head[0] = 0;
    mx_live(ui, s, seq);
}

/* The MIXER's master page (RIGHT past T8): one row per master knob with its byte and a bar, and a
 * plain words line for the knob under the cursor. Every knob that never reaches the chip's sounds
 * (the plate, the chorus, LEVEL, GLUE, TILT, AIR, SPREAD, DRIVE: they shape the CPU stream of
 * drums, bass and CPU keys only) says CPU SOUNDS in that line; the screen is 53 characters wide.
 * The tracker's dark palette, like PROJECT, not the desk's cream. */
#define MASTER_BAR_X PT_CX(18)
#define MASTER_BAR_W 120
static const char *master_help(int i)
{
    static const char *const help[PT_MK_COUNT] = {
        "PLATE (CPU SOUNDS): HOW BIG THE ROOM IS",
        "PLATE (CPU SOUNDS): DARK TO BRIGHT",
        "PLATE (CPU SOUNDS): THE GAP BEFORE THE WASH",
        "PLATE (CPU SOUNDS): HOW MUCH COMES BACK",
        "JUNO CHORUS (CPU SOUNDS): OFF, I, II, I+II",
        "JUNO CHORUS (CPU SOUNDS): HOW WIDE IT WOBBLES",
        "JUNO CHORUS (CPU SOUNDS): DARK TO BRIGHT",
        "CPU SOUNDS ONLY: DRUMS BASS KEYS. CC UNITY",
        "Y+X STUTTER LENGTH: 1/4 1/8 1/16 1/32",
        "HOW FAR BASS, KEYS AND SYNTHS DIP ON EACH KICK",
        "HOW FAST THEY COME BACK AFTER THE KICK",
        "HOW MUCH OF THE DIP THE SYNTHS TAKE",
        "BUS COMPRESSOR ON THE CPU SOUNDS. 00 OFF",
        "CPU SOUNDS. 80 FLAT. LOWER LOWS UP, HIGHER HIGHS",
        "CPU SOUNDS. 8 KHZ SHELF, UP TO +6 DB. 00 OFF",
        "PAD AND LEAD OVER TWO VOICES, L AND R. 00 OFF",
        "CPU TOP END WIDENED (HATS, CLAP). MONO SAFE. 00 OFF",
        "SOFT CLIP ON THE CPU SOUNDS: ROUNDS THE KICK. 00 OFF" };
    return (i >= 0 && i < PT_MK_COUNT) ? help[i] : "";
}

static void draw_master(const pt_ui_t *ui, const pt_song_t *s, const pt_seq_t *seq)
{
    char b[4];
    int i, k = ui->master_cursor < 0 ? 0 : ui->master_cursor >= PT_MK_COUNT ? PT_MK_COUNT - 1 : ui->master_cursor;
    title("MASTER", s->name, seq, ui);
    for (i = 0; i < PT_MK_COUNT; i++) {
        int y = GRID_Y + i * 8, cur = i == k, v = s->master[i], w = v * MASTER_BAR_W / 255;
        pt_text(0, y, pt_master_label(i), cur ? PT_C_TEXT : PT_C_DIM, PT_C_NONE);
        hex2((uint8_t)v, b);
        cell(PT_CX(14), y, b, cur ? ST_CURSOR : ST_NORMAL, 0);
        pt_fill(MASTER_BAR_X, y + 2, MASTER_BAR_W, 4, PT_C_PANEL);
        if (w) pt_fill(MASTER_BAR_X, y + 2, w, 4, cur ? PT_C_ACCENT : PT_C_ACCENT_DK);
        if (v != pt_master_default_byte(i)) pt_text(MASTER_BAR_X + MASTER_BAR_W + 6, y, "*", PT_C_DIM, PT_C_NONE);   /* off the shipped byte */
    }
    pt_text(0, GRID_Y + (PT_MK_COUNT + 1) * 8, master_help(k), PT_C_TEXT, PT_C_NONE);
    pt_text(0, GRID_Y + (PT_MK_COUNT + 3) * 8, "LEVEL, GLUE, TILT AND AIR REACH THE CPU SOUNDS ONLY,", PT_C_DIM, PT_C_NONE);
    pt_text(0, GRID_Y + (PT_MK_COUNT + 4) * 8, "NOT THE SYNTH, HARDWARE KEYS OR SAMPLES.  * = MOVED", PT_C_DIM, PT_C_NONE);
    footer(ui, "A+LT/RT 1  A+UP/DN 16  A+B DEFAULT  LEFT BACK");
}

/* ------------------------------------------------------------- entry */

void pt_screens_draw(uint8_t *fb, uint16_t *pal565, const pt_ui_t *ui,
                     const pt_song_t *song, const pt_seq_t *seq)
{
    pt_draw_begin(fb);
    if (pal565) pt_draw_palette(pal565);
    if (pt_inst_panel(ui, song)) { draw_synth_panel(fb, ui, song); return; }
    if (ui->view == PT_V_MIXER && !ui->mixer_page) { draw_mixer(fb, ui, song, seq); return; }
    if (pt_page(ui, song) == PT_PAGE_DRUMS) { draw_drums(fb, ui, song, seq); return; }
    if (pt_page(ui, song) == PT_PAGE_BASS) { draw_bass(fb, ui, song, seq); return; }
    pt_clear(PT_C_BG);
    switch (ui->view) {
    case PT_V_SONG: draw_song(ui, song, seq); break;
    case PT_V_CHAIN: draw_chain(ui, song, seq); break;
    case PT_V_PHRASE: draw_phrase(ui, song, seq); break;
    case PT_V_INSTRUMENT: draw_instrument(ui, song, seq); break;
    case PT_V_TABLE: draw_table(ui, song, seq); break;
    case PT_V_GROOVE: draw_groove(ui, song, seq); break;
    case PT_V_SCENE: draw_scene(ui, song, seq); break;
    case PT_V_PROJECT: draw_project(ui, song, seq); break;
    case PT_V_PERFORM: draw_perform(ui, song, seq); break;
    case PT_V_MIXER: draw_master(ui, song, seq); break;   /* the strips returned above */
    default: break;
    }
}

void pt_screens_live(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *song, const pt_seq_t *seq)
{
    pt_draw_begin(fb);
    switch (pt_page(ui, song)) {
    case PT_PAGE_MIXER: if (mx_ready) mx_live(ui, song, seq); break;
    case PT_PAGE_DRUMS: if (dr_ready) dr_live(fb, ui, song, seq); break;
    case PT_PAGE_BASS: if (bs_ready) bs_live(fb, ui, song, seq); break;
    default: break;
    }
}

/* Weak default so trk/ui test binaries link without a HAL; the real HAL overrides it. */
__attribute__((weak)) const char *pt_hal_diag(void) { return ""; }
__attribute__((weak)) const char *pt_hal_diag_synth(void) { return ""; }
__attribute__((weak)) const char *pt_hal_diag_frame(void) { return ""; }
