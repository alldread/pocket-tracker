/* app.c: the tracker's brain. Owns the song, the sequencer and the UI state,
 * turns Pocket buttons into M8 style keys and runs every editing shortcut.
 * Drawing lives in ui/screens.c. See docs/CONTROLS.md for the scheme. */
#include "app.h"
#include "../ui/screens.h"
#ifdef PT_HOST
#include <stdlib.h>   /* PT_SOLO, PT_SONG */
#include <string.h>
#endif

static pt_song_t g_song;
static pt_seq_t  g_seq;
static pt_ui_t   g_ui;

pt_ui_t   *pt_app_ui(void)   { return &g_ui; }
pt_song_t *pt_app_song(void) { return &g_song; }
pt_seq_t  *pt_app_seq(void)  { return &g_seq; }

#define DOUBLE_TAP_MS 320
#define MSG_MS 1600

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int wrapi(int v, int n) { v %= n; return v < 0 ? v + n : v; }

static void str_copy(char *d, const char *s, int n)
{
    int i = 0;
    while (i < n - 1 && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static int strlen_(const char *s) { int n = 0; while (s[n]) n++; return n; }

void pt_app_message(const char *s)
{
    str_copy(g_ui.msg, s, PT_MSG_LEN);
    g_ui.msg_until = g_ui.ms + MSG_MS;
    g_ui.dirty = 1;
}

const char *pt_view_name(int view)
{
    static const char *n[PT_V_COUNT] = {
        "SONG", "CHAIN", "PHRASE", "INSTRUMENT", "TABLE", "GROOVE", "SCENE", "PROJECT", "PERFORM", "MIXER"};
    return (view >= 0 && view < PT_V_COUNT) ? n[view] : "?";
}

/* ------------------------------------------------------------- grid cells */

enum { CK_NONE = 0, CK_CHAIN, CK_PHRASE, CK_TSP, CK_NOTE, CK_VEL, CK_INST, CK_FX, CK_FXV,
       CK_TBLTSP, CK_TBLVOL, CK_GROOVE, CK_SCENEROW, CK_BIT };

typedef struct { uint8_t *p; int kind; int bit; } cell_t;

static void grid_dims(const pt_ui_t *ui, int *rows, int *cols)
{
    switch (ui->view) {
    case PT_V_SONG:   *rows = PT_SONG_ROWS;  *cols = PT_TRACKS; break;
    case PT_V_CHAIN:  *rows = PT_CHAIN_LEN;  *cols = 2; break;
    case PT_V_PHRASE: *rows = PT_STEPS;      *cols = PT_PC_COUNT; break;
    case PT_V_TABLE:  *rows = PT_TABLE_ROWS; *cols = PT_TC_COUNT; break;
    case PT_V_GROOVE: *rows = PT_GROOVE_LEN; *cols = 1; break;
    case PT_V_SCENE:  *rows = PT_SCENES;     *cols = PT_SC_COLS; break;
    default: *rows = 0; *cols = 0; break;
    }
}

static int *cur_row(pt_ui_t *ui)
{
    switch (ui->view) {
    case PT_V_SONG: return &ui->song_row;
    case PT_V_CHAIN: return &ui->chain_pos;
    case PT_V_PHRASE: return &ui->phrase_row;
    case PT_V_TABLE: return &ui->table_row;
    case PT_V_GROOVE: return &ui->groove_row;
    case PT_V_SCENE: return &ui->scene_id;
    case PT_V_INSTRUMENT: return &ui->inst_cursor;
    case PT_V_PROJECT: return &ui->project_cursor;
    default: return &ui->song_row;
    }
}

static int *cur_col(pt_ui_t *ui)
{
    switch (ui->view) {
    case PT_V_SONG: return &ui->track;
    case PT_V_CHAIN: return &ui->chain_col;
    case PT_V_PHRASE: return &ui->phrase_col;
    case PT_V_TABLE: return &ui->table_col;
    case PT_V_SCENE: return &ui->scene_col;
    default: return &ui->groove_row; /* unused single column */
    }
}

static int is_grid_view(int v)
{
    return v == PT_V_SONG || v == PT_V_CHAIN || v == PT_V_PHRASE || v == PT_V_TABLE ||
           v == PT_V_GROOVE || v == PT_V_SCENE;
}

static int cell_at(pt_ui_t *ui, pt_song_t *s, int row, int col, cell_t *c)
{
    c->p = 0; c->kind = CK_NONE; c->bit = 0;
    switch (ui->view) {
    case PT_V_SONG:
        c->p = &s->song[row][col]; c->kind = CK_CHAIN; return 1;
    case PT_V_CHAIN:
        if (col == 0) { c->p = &s->chain[ui->chain_id].phrase[row]; c->kind = CK_PHRASE; }
        else { c->p = (uint8_t *)&s->chain[ui->chain_id].transpose[row]; c->kind = CK_TSP; }
        return 1;
    case PT_V_PHRASE: {
        pt_step_t *st = &s->phrase[ui->phrase_id].step[row];
        switch (col) {
        case PT_PC_NOTE: c->p = &st->note; c->kind = CK_NOTE; break;
        case PT_PC_VEL:  c->p = &st->vel;  c->kind = CK_VEL; break;
        case PT_PC_INST: c->p = &st->inst; c->kind = CK_INST; break;
        default: {
            int f = (col - PT_PC_FX1) / 2;
            if ((col - PT_PC_FX1) & 1) { c->p = &st->fxv[f]; c->kind = CK_FXV; }
            else { c->p = &st->fx[f]; c->kind = CK_FX; }
        }
        }
        return 1;
    }
    case PT_V_TABLE: {
        pt_table_row_t *tr = &s->table[ui->table_id].row[row];
        switch (col) {
        case PT_TC_TSP: c->p = &tr->transpose; c->kind = CK_TBLTSP; break;
        case PT_TC_VOL: c->p = &tr->vol; c->kind = CK_TBLVOL; break;
        default: {
            int f = (col - PT_TC_FX1) / 2;
            if ((col - PT_TC_FX1) & 1) { c->p = &tr->fxv[f]; c->kind = CK_FXV; }
            else { c->p = &tr->fx[f]; c->kind = CK_FX; }
        }
        }
        return 1;
    }
    case PT_V_GROOVE:
        c->p = &s->groove_list[ui->groove_id].ticks[row]; c->kind = CK_GROOVE; return 1;
    case PT_V_SCENE:
        if (col == 0) { c->p = &s->scene[row].song_row; c->kind = CK_SCENEROW; }
        else if (col <= 8) { c->p = &s->scene[row].mute_mask; c->kind = CK_BIT; c->bit = col - 1; }
        else { c->p = &s->scene[row].fx_latch; c->kind = CK_BIT; c->bit = col - 9; }
        return 1;
    default: return 0;
    }
}

static int cell_empty(const cell_t *c)
{
    switch (c->kind) {
    case CK_NOTE: return *c->p == PT_NOTE_NONE;
    case CK_FX: return *c->p == PT_FX_NONE;
    case CK_TSP: return 0;
    case CK_FXV: return 0;
    case CK_SCENEROW: return 0;
    case CK_BIT: return !((*c->p >> c->bit) & 1);
    default: return *c->p == PT_NONE;
    }
}

/* The companion FX command of a value column (for TBL/GRV clones). */
static uint8_t fx_of_value_col(pt_ui_t *ui, pt_song_t *s, int row, int col)
{
    cell_t c;
    if (ui->view == PT_V_PHRASE && col >= PT_PC_FXV1 && ((col - PT_PC_FX1) & 1)) {
        cell_at(ui, s, row, col - 1, &c); return *c.p;
    }
    if (ui->view == PT_V_TABLE && col >= PT_TC_FXV1 && ((col - PT_TC_FX1) & 1)) {
        cell_at(ui, s, row, col - 1, &c); return *c.p;
    }
    return PT_FX_NONE;
}

static void remember(pt_ui_t *ui, const cell_t *c)
{
    switch (c->kind) {
    case CK_CHAIN: if (*c->p != PT_NONE) ui->last_chain = *c->p; break;
    case CK_PHRASE: if (*c->p != PT_NONE) ui->last_phrase = *c->p; break;
    case CK_TSP: ui->last_tsp = *c->p; break;
    case CK_NOTE: if (PT_NOTE_IS_PITCH(*c->p)) ui->last_note = *c->p; break;
    case CK_VEL: if (*c->p != PT_NONE) ui->last_vel = *c->p; break;
    case CK_INST: if (*c->p != PT_NONE) ui->last_inst = *c->p; break;
    case CK_FX: if (*c->p) ui->last_fx = *c->p; break;
    case CK_FXV: ui->last_fxv = *c->p; break;
    case CK_TBLTSP: if (*c->p != PT_NONE) ui->last_tbl_tsp = *c->p; break;
    case CK_TBLVOL: if (*c->p != PT_NONE) ui->last_tbl_vol = *c->p; break;
    case CK_GROOVE: if (*c->p != PT_NONE) ui->last_groove = *c->p; break;
    default: break;
    }
}

static void cell_insert_default(pt_ui_t *ui, cell_t *c)
{
    switch (c->kind) {
    case CK_CHAIN: *c->p = ui->last_chain; break;
    case CK_PHRASE: *c->p = ui->last_phrase; break;
    case CK_NOTE: *c->p = ui->last_note; break;
    case CK_VEL: *c->p = ui->last_vel; break;
    case CK_INST: *c->p = ui->last_inst; break;
    case CK_FX: *c->p = ui->last_fx ? ui->last_fx : PT_FX_ARP; break;
    case CK_TBLTSP: *c->p = ui->last_tbl_tsp; break;
    case CK_TBLVOL: *c->p = ui->last_tbl_vol; break;
    case CK_GROOVE: *c->p = ui->last_groove; break;
    case CK_BIT: *c->p |= (uint8_t)(1u << c->bit); break;
    default: break;
    }
}

/* EDIT + OPTION: delete / cut. Empty note becomes a note off, like the M8. */
static void cell_clear(pt_ui_t *ui, cell_t *c)
{
    remember(ui, c);
    switch (c->kind) {
    case CK_NOTE: *c->p = (*c->p == PT_NOTE_NONE) ? PT_NOTE_OFF : PT_NOTE_NONE; break;
    case CK_FX: *c->p = PT_FX_NONE; break;
    case CK_FXV: *c->p = 0; break;
    case CK_TSP: *c->p = 0; break;
    case CK_SCENEROW: *c->p = 0; break;
    case CK_BIT: *c->p &= (uint8_t)~(1u << c->bit); break;
    default: *c->p = PT_NONE; break;
    }
}

/* EDIT + direction. dir: +-1 small, +-2 large (sign = direction). */
static void cell_nudge(pt_ui_t *ui, pt_song_t *s, int row, cell_t *c, int dir)
{
    int big = dir > 1 || dir < -1, up = dir > 0, v;
    if (cell_empty(c) && c->kind != CK_BIT) { cell_insert_default(ui, c); remember(ui, c); return; }
    switch (c->kind) {
    case CK_CHAIN:  *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 0, PT_CHAINS - 1); break;
    case CK_PHRASE: *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 0, PT_PHRASES - 1); break;
    case CK_INST:   *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 0, PT_INSTRUMENTS - 1); break;
    case CK_TSP:    *(int8_t *)c->p = (int8_t)clampi(*(int8_t *)c->p + (up ? 1 : -1) * (big ? 12 : 1), -64, 64); break;
    case CK_NOTE:
        if (*c->p == PT_NOTE_OFF) { *c->p = ui->last_note; break; }
        *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 12 : 1), 1, 128); break;
    case CK_VEL:    *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 0, 0x7F); break;
    case CK_FX: {
        int n = big ? 8 : 1;
        while (n-- > 0) *c->p = pt_fx_step(*c->p, up ? 1 : -1);
        break;
    }
    case CK_FXV:    *c->p = (uint8_t)wrapi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 256); break;
    case CK_TBLTSP: *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 12 : 1), 0x80 - 48, 0x80 + 48); break;
    case CK_TBLVOL: *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 0, 0xFE); break;
    case CK_GROOVE:
        v = clampi(*c->p + (up ? 1 : -1), 0, 0x30);
        if (big) {
            /* keep the pair's sum: the row below (or above) moves the other way */
            int other = row + 1 < PT_GROOVE_LEN ? row + 1 : row - 1;
            uint8_t *o = &s->groove_list[ui->groove_id].ticks[other];
            if (other >= 0 && *o != PT_NONE && *o - (v - *c->p) >= 0) *o = (uint8_t)(*o - (v - *c->p));
        }
        *c->p = (uint8_t)v;
        break;
    case CK_SCENEROW: *c->p = (uint8_t)clampi(*c->p + (up ? 1 : -1) * (big ? 16 : 1), 0, PT_SONG_ROWS - 1); break;
    case CK_BIT: *c->p ^= (uint8_t)(1u << c->bit); break;
    default: break;
    }
    remember(ui, c);
}

/* ---------------------------------------------------------- clone / new */

static int new_unused(pt_ui_t *ui, pt_song_t *s, int row, int col)
{
    cell_t c;
    int id = -1;
    if (!cell_at(ui, s, row, col, &c)) return 0;
    switch (c.kind) {
    case CK_CHAIN:  id = pt_song_find_free_chain(s); if (id >= 0) *c.p = (uint8_t)id; break;
    case CK_PHRASE: id = pt_song_find_free_phrase(s); if (id >= 0) *c.p = (uint8_t)id; break;
    case CK_INST:   id = pt_song_find_free_inst(s); if (id >= 0) { *c.p = (uint8_t)id; s->inst[id].used = 1; } break;
    case CK_FXV: {
        uint8_t fx = fx_of_value_col(ui, s, row, col);
        if (fx == PT_FX_TBL || fx == PT_FX_TBX) { id = pt_song_find_free_table(s); if (id >= 0) *c.p = (uint8_t)id; }
        else if (fx == PT_FX_GRV || fx == PT_FX_GGR) {
            int g;
            for (g = 0; g < PT_GROOVES; g++) if (s->groove_list[g].ticks[0] == PT_NONE) { id = g; break; }
            if (id >= 0) *c.p = (uint8_t)id;
        }
        break;
    }
    default: return 0;
    }
    if (id < 0) { pt_app_message("NO FREE SLOT"); return 1; }
    remember(ui, &c);
    pt_app_message("NEW");
    return 1;
}

static void copy_bytes(void *d, const void *src, int n)
{
    uint8_t *a = (uint8_t *)d; const uint8_t *b = (const uint8_t *)src;
    while (n-- > 0) *a++ = *b++;
}

static int clone_cell(pt_ui_t *ui, pt_song_t *s, int row, int col, int deep)
{
    cell_t c;
    int id = -1, src;
    if (!cell_at(ui, s, row, col, &c) || cell_empty(&c)) return 0;
    src = *c.p;
    switch (c.kind) {
    case CK_CHAIN:
        id = pt_song_find_free_chain(s);
        if (id < 0) break;
        s->chain[id] = s->chain[src];
        if (deep) {
            int i;
            for (i = 0; i < PT_CHAIN_LEN; i++) {
                int ph = s->chain[id].phrase[i], np;
                if (ph == PT_NONE) break;
                np = pt_song_find_free_phrase(s);
                if (np < 0) break;
                s->phrase[np] = s->phrase[ph];
                s->chain[id].phrase[i] = (uint8_t)np;
            }
        }
        *c.p = (uint8_t)id;
        break;
    case CK_PHRASE:
        id = pt_song_find_free_phrase(s);
        if (id < 0) break;
        s->phrase[id] = s->phrase[src];
        *c.p = (uint8_t)id;
        break;
    case CK_INST:
        id = pt_song_find_free_inst(s);
        if (id < 0) break;
        s->inst[id] = s->inst[src];
        s->inst[id].used = 1;
        if (s->inst[src].table == src) { s->table[id] = s->table[src]; s->inst[id].table = (uint8_t)id; }
        *c.p = (uint8_t)id;
        break;
    case CK_FXV: {
        uint8_t fx = fx_of_value_col(ui, s, row, col);
        if (fx == PT_FX_TBL || fx == PT_FX_TBX) {
            id = pt_song_find_free_table(s);
            if (id >= 0) { s->table[id] = s->table[src]; *c.p = (uint8_t)id; }
        } else if (fx == PT_FX_GRV || fx == PT_FX_GGR) {
            int g;
            for (g = 0; g < PT_GROOVES; g++) if (s->groove_list[g].ticks[0] == PT_NONE) { id = g; break; }
            if (id >= 0) { s->groove_list[id] = s->groove_list[src]; *c.p = (uint8_t)id; }
        } else return 0;
        break;
    }
    default: return 0;
    }
    if (id < 0) { pt_app_message("NO FREE SLOT"); return 1; }
    remember(ui, &c);
    pt_app_message(deep ? "DEEP CLONE" : "CLONE");
    return 1;
}

/* ------------------------------------------------------- selection ops */

static void sel_bounds(pt_ui_t *ui, int *r0, int *r1, int *c0, int *c1)
{
    int r = *cur_row(ui), c = *cur_col(ui);
    *r0 = ui->sel_r0 < r ? ui->sel_r0 : r; *r1 = ui->sel_r0 < r ? r : ui->sel_r0;
    *c0 = ui->sel_c0 < c ? ui->sel_c0 : c; *c1 = ui->sel_c0 < c ? c : ui->sel_c0;
    if (*r1 - *r0 >= PT_CLIP_ROWS) *r1 = *r0 + PT_CLIP_ROWS - 1;
}

static void sel_copy(pt_ui_t *ui, pt_song_t *s, int cut)
{
    int r0, r1, c0, c1, r, c;
    cell_t cell;
    sel_bounds(ui, &r0, &r1, &c0, &c1);
    ui->clip_rows = r1 - r0 + 1; ui->clip_cols = c1 - c0 + 1;
    ui->clip_view = ui->view; ui->clip_col0 = c0;
    for (r = r0; r <= r1; r++)
        for (c = c0; c <= c1; c++) {
            if (!cell_at(ui, s, r, c, &cell)) continue;
            ui->clip[r - r0][c - c0] = cell.kind == CK_BIT ? (uint8_t)((*cell.p >> cell.bit) & 1) : *cell.p;
            if (cut) cell_clear(ui, &cell);
        }
    ui->sel_on = 0;
    pt_app_message(cut ? "CUT" : "COPIED");
}

static void paste(pt_ui_t *ui, pt_song_t *s)
{
    int rows, cols, r, c, r0 = *cur_row(ui), c0 = *cur_col(ui);
    cell_t cell;
    if (ui->clip_rows == 0) { pt_app_message("NOTHING TO PASTE"); return; }
    if (ui->clip_view != ui->view) { pt_app_message("CLIPBOARD IS FROM ANOTHER VIEW"); return; }
    grid_dims(ui, &rows, &cols);
    for (r = 0; r < ui->clip_rows && r0 + r < rows; r++)
        for (c = 0; c < ui->clip_cols && c0 + c < cols; c++) {
            if (!cell_at(ui, s, r0 + r, c0 + c, &cell)) continue;
            if (cell.kind == CK_BIT) {
                if (ui->clip[r][c]) *cell.p |= (uint8_t)(1u << cell.bit); else *cell.p &= (uint8_t)~(1u << cell.bit);
            } else *cell.p = ui->clip[r][c];
        }
    pt_app_message("PASTED");
}

static void interpolate(pt_ui_t *ui, pt_song_t *s)
{
    int r0, r1, c0, c1, r;
    cell_t a, b, cell;
    sel_bounds(ui, &r0, &r1, &c0, &c1);
    if (c0 != c1 || r1 - r0 < 2) { paste(ui, s); return; }
    cell_at(ui, s, r0, c0, &a); cell_at(ui, s, r1, c0, &b);
    if (cell_empty(&a) || cell_empty(&b) || a.kind == CK_FX || a.kind == CK_BIT) { pt_app_message("NEED VALUES AT BOTH ENDS"); return; }
    for (r = r0 + 1; r < r1; r++) {
        int v;
        cell_at(ui, s, r, c0, &cell);
        if (a.kind == CK_TSP) v = *(int8_t *)a.p + (*(int8_t *)b.p - *(int8_t *)a.p) * (r - r0) / (r1 - r0);
        else v = *a.p + ((int)*b.p - (int)*a.p) * (r - r0) / (r1 - r0);
        *cell.p = (uint8_t)v;
    }
    ui->sel_on = 0;
    pt_app_message("INTERPOLATED");
}

static void sel_nudge(pt_ui_t *ui, pt_song_t *s, int dir)
{
    int r0, r1, c0, c1, r, c;
    cell_t cell;
    sel_bounds(ui, &r0, &r1, &c0, &c1);
    for (r = r0; r <= r1; r++)
        for (c = c0; c <= c1; c++)
            if (cell_at(ui, s, r, c, &cell) && !cell_empty(&cell)) cell_nudge(ui, s, r, &cell, dir);
}

/* --------------------------------------------------------------- views */

static void follow_into(pt_ui_t *ui, pt_song_t *s, int from, int to)
{
    if (to == PT_V_CHAIN && from == PT_V_SONG) {
        uint8_t c = s->song[ui->song_row][ui->track];
        if (c != PT_NONE) ui->chain_id = c;
    } else if (to == PT_V_PHRASE && from == PT_V_CHAIN) {
        uint8_t p = s->chain[ui->chain_id].phrase[ui->chain_pos];
        if (p != PT_NONE) ui->phrase_id = p;
    } else if (to == PT_V_INSTRUMENT && from == PT_V_PHRASE) {
        int r;
        for (r = ui->phrase_row; r >= 0; r--) {
            uint8_t i = s->phrase[ui->phrase_id].step[r].inst;
            if (i != PT_NONE) { ui->inst_id = i; break; }
        }
    } else if (to == PT_V_TABLE && from == PT_V_INSTRUMENT) {
        ui->table_id = s->inst[ui->inst_id].table;
    }
}

static void set_view(pt_ui_t *ui, pt_song_t *s, int v)
{
    if (v == ui->view) return;
    follow_into(ui, s, ui->view, v);
    ui->drum_pad = -1;
    ui->mixer_page = 0;           /* the MIXER opens on its strips */
    ui->prev_view = ui->view;
    ui->view = v;
    ui->sel_on = 0;
    ui->dirty = 1;
}

/* SHIFT + direction on the view map. */
static void navigate(pt_ui_t *ui, pt_song_t *s, uint32_t dir)
{
    int v = ui->view, n = -1;
    switch (v) {
    case PT_V_SONG:
        n = dir == PT_K_RIGHT ? PT_V_CHAIN : dir == PT_K_UP ? PT_V_PROJECT : dir == PT_K_LEFT ? PT_V_PERFORM : -1; break;
    case PT_V_CHAIN:
        n = dir == PT_K_LEFT ? PT_V_SONG : dir == PT_K_RIGHT ? PT_V_PHRASE : dir == PT_K_UP ? PT_V_MIXER : -1; break;
    case PT_V_PHRASE:
        n = dir == PT_K_LEFT ? PT_V_CHAIN : dir == PT_K_RIGHT ? PT_V_INSTRUMENT : dir == PT_K_UP ? PT_V_GROOVE : -1; break;
    case PT_V_INSTRUMENT:
        n = dir == PT_K_LEFT ? PT_V_PHRASE : dir == PT_K_RIGHT ? PT_V_TABLE : dir == PT_K_UP ? PT_V_SCENE : -1; break;
    case PT_V_TABLE:
        n = dir == PT_K_LEFT ? PT_V_INSTRUMENT : -1; break;
    case PT_V_PROJECT:
        n = dir == PT_K_DOWN ? PT_V_SONG : dir == PT_K_RIGHT ? PT_V_MIXER : -1; break;
    case PT_V_MIXER:
        n = dir == PT_K_DOWN ? PT_V_CHAIN : dir == PT_K_LEFT ? PT_V_PROJECT : dir == PT_K_RIGHT ? PT_V_GROOVE : -1; break;
    case PT_V_GROOVE:
        n = dir == PT_K_DOWN ? PT_V_PHRASE : dir == PT_K_RIGHT ? PT_V_SCENE : dir == PT_K_LEFT ? PT_V_MIXER : -1; break;
    case PT_V_SCENE:
        n = dir == PT_K_DOWN ? PT_V_INSTRUMENT : dir == PT_K_LEFT ? PT_V_GROOVE : -1; break;
    case PT_V_PERFORM:
        n = (dir == PT_K_RIGHT || dir == PT_K_LEFT) ? PT_V_SONG : -1; break;
    }
    if (n >= 0) {
        if (n == PT_V_PERFORM) ui->live = 1;
        if (v == PT_V_PERFORM) ui->live = 0;
        set_view(ui, s, n);
    }
}

static void select_ring(pt_ui_t *ui, pt_song_t *s)
{
    static const int ring[9] = {PT_V_SONG, PT_V_CHAIN, PT_V_PHRASE, PT_V_INSTRUMENT, PT_V_TABLE, PT_V_GROOVE, PT_V_SCENE, PT_V_PROJECT, PT_V_MIXER};
    int i;
    for (i = 0; i < 9; i++) if (ring[i] == ui->view) break;
    set_view(ui, s, ring[(i + 1) % 9]);
}

static void toggle_perform(pt_ui_t *ui, pt_song_t *s)
{
    if (ui->view == PT_V_PERFORM) { ui->live = 0; set_view(ui, s, PT_V_SONG); }
    else { ui->live = 1; set_view(ui, s, PT_V_PERFORM); }
}

/* ------------------------------------------------------------ movement */

int pt_inst_panel(const pt_ui_t *ui, const pt_song_t *s)
{
    const pt_instrument_t *in = &s->inst[ui->inst_id];
    return ui->view == PT_V_INSTRUMENT && !ui->inst_list && in->used && in->kind == PT_KIND_SYNTH;
}

int pt_page(const pt_ui_t *ui, const pt_song_t *s)
{
    const pt_instrument_t *in = &s->inst[ui->inst_id];
    if (ui->view == PT_V_MIXER) return ui->mixer_page ? PT_PAGE_NONE : PT_PAGE_MIXER;   /* the master page is a plain text screen */
    if (pt_inst_panel(ui, s)) return PT_PAGE_SYNTH;
    if (ui->view == PT_V_INSTRUMENT && !ui->inst_list && in->used && in->kind == PT_KIND_DRUM) return PT_PAGE_DRUMS;
    if (ui->view == PT_V_INSTRUMENT && !ui->inst_list && in->used && in->kind == PT_KIND_BASS) return PT_PAGE_BASS;
    return PT_PAGE_NONE;
}

/* The kinds whose INSTRUMENT view is a page (B taps between it and the list). */
static int kind_has_page(int kind) { return kind == PT_KIND_SYNTH || kind == PT_KIND_DRUM || kind == PT_KIND_BASS; }

/* The knob panel only has the 16 params, so its cursor never rests on NAME .. MIDI CH. */
static void panel_cursor_fix(pt_ui_t *ui, const pt_song_t *s)
{
    if (pt_inst_panel(ui, s) && ui->inst_cursor < PT_IC_PARAM0) ui->inst_cursor = PT_IC_PARAM0;
}

static void move_cursor(pt_ui_t *ui, pt_song_t *s, uint32_t dir)
{
    int rows, cols, *r, *c;
    if (pt_inst_panel(ui, s)) {
        /* LEFT / RIGHT pick the knob (running on to the next page), UP / DOWN flip the page */
        int k = ui->inst_cursor - PT_IC_PARAM0, page = k / PT_SYN_KNOBS;
        if (dir == PT_K_LEFT) k--;
        if (dir == PT_K_RIGHT) k++;
        if (dir == PT_K_UP && page > 0) k -= PT_SYN_KNOBS;
        if (dir == PT_K_DOWN && page < PT_SYN_PAGES - 1) k += PT_SYN_KNOBS;
        ui->inst_cursor = PT_IC_PARAM0 + clampi(k, 0, PT_INST_PARAMS - 1);
        return;
    }
    if (ui->view == PT_V_INSTRUMENT) {
        if (dir == PT_K_UP) ui->inst_cursor = ui->inst_cursor >= PT_IC_PARAM0 + 2 ? ui->inst_cursor - 2 : ui->inst_cursor > 0 ? ui->inst_cursor - 1 : 0;
        else if (dir == PT_K_DOWN) ui->inst_cursor = ui->inst_cursor < PT_IC_PARAM0 ? ui->inst_cursor + 1 : clampi(ui->inst_cursor + 2, 0, PT_IC_COUNT - 1);
        else if (dir == PT_K_LEFT && ui->inst_cursor >= PT_IC_PARAM0 && ((ui->inst_cursor - PT_IC_PARAM0) & 1)) ui->inst_cursor--;
        else if (dir == PT_K_RIGHT && ui->inst_cursor >= PT_IC_PARAM0 && !((ui->inst_cursor - PT_IC_PARAM0) & 1)) ui->inst_cursor++;
        if (ui->inst_cursor >= PT_IC_COUNT) ui->inst_cursor = PT_IC_COUNT - 1;
        return;
    }
    if (ui->view == PT_V_PROJECT) {
        if (dir == PT_K_UP) ui->project_cursor = clampi(ui->project_cursor - 1, 0, PT_PR_COUNT - 1);
        if (dir == PT_K_DOWN) ui->project_cursor = clampi(ui->project_cursor + 1, 0, PT_PR_COUNT - 1);
        return;
    }
    if (!is_grid_view(ui->view)) return;
    grid_dims(ui, &rows, &cols);
    r = cur_row(ui); c = cur_col(ui);
    if (dir == PT_K_UP) *r = clampi(*r - 1, 0, rows - 1);
    if (dir == PT_K_DOWN) *r = clampi(*r + 1, 0, rows - 1);
    if (dir == PT_K_LEFT) *c = clampi(*c - 1, 0, cols - 1);
    if (dir == PT_K_RIGHT) *c = clampi(*c + 1, 0, cols - 1);
    (void)s;
}

/* OPTION + direction: jumps. */
static void option_jump(pt_ui_t *ui, pt_song_t *s, uint32_t dir)
{
    int up = dir == PT_K_UP, down = dir == PT_K_DOWN, left = dir == PT_K_LEFT, right = dir == PT_K_RIGHT;
    switch (ui->view) {
    case PT_V_SONG:
        if (up) ui->song_row = clampi(ui->song_row - 16, 0, PT_SONG_ROWS - 1);
        if (down) ui->song_row = clampi(ui->song_row + 16, 0, PT_SONG_ROWS - 1);
        if (left || right) {
            /* solo everything on one side of the cursor */
            int t;
            for (t = 0; t < PT_TRACKS; t++)
                pt_seq_set_solo(&g_seq, t, left ? t <= ui->track : t >= ui->track);
            pt_app_message(left ? "SOLO LEFT" : "SOLO RIGHT");
        }
        break;
    case PT_V_CHAIN:
        if (left) ui->track = clampi(ui->track - 1, 0, PT_TRACKS - 1);
        if (right) ui->track = clampi(ui->track + 1, 0, PT_TRACKS - 1);
        if (left || right) { uint8_t c = s->song[ui->song_row][ui->track]; if (c != PT_NONE) ui->chain_id = c; }
        if (up || down) {
            int r = ui->song_row + (up ? -1 : 1);
            while (r >= 0 && r < PT_SONG_ROWS && s->song[r][ui->track] == PT_NONE) r += up ? -1 : 1;
            if (r >= 0 && r < PT_SONG_ROWS) { ui->song_row = r; ui->chain_id = s->song[r][ui->track]; }
        }
        break;
    case PT_V_PHRASE:
        if (left) ui->track = clampi(ui->track - 1, 0, PT_TRACKS - 1);
        if (right) ui->track = clampi(ui->track + 1, 0, PT_TRACKS - 1);
        if (left || right) {
            uint8_t c = s->song[ui->song_row][ui->track];
            if (c != PT_NONE) { ui->chain_id = c; if (s->chain[c].phrase[ui->chain_pos] != PT_NONE) ui->phrase_id = s->chain[c].phrase[ui->chain_pos]; }
        }
        if (up || down) {
            int p = ui->chain_pos + (up ? -1 : 1);
            if (p >= 0 && p < PT_CHAIN_LEN && s->chain[ui->chain_id].phrase[p] != PT_NONE) { ui->chain_pos = p; ui->phrase_id = s->chain[ui->chain_id].phrase[p]; }
        }
        break;
    case PT_V_INSTRUMENT:
        ui->drum_pad = -1;
        if (left) ui->inst_id = clampi(ui->inst_id - 1, 0, PT_INSTRUMENTS - 1);
        if (right) ui->inst_id = clampi(ui->inst_id + 1, 0, PT_INSTRUMENTS - 1);
        if (up) ui->inst_id = clampi(ui->inst_id - 16, 0, PT_INSTRUMENTS - 1);
        if (down) ui->inst_id = clampi(ui->inst_id + 16, 0, PT_INSTRUMENTS - 1);
        break;
    case PT_V_TABLE:
        if (left) ui->table_id = clampi(ui->table_id - 1, 0, PT_TABLES - 1);
        if (right) ui->table_id = clampi(ui->table_id + 1, 0, PT_TABLES - 1);
        if (up) ui->table_id = clampi(ui->table_id - 16, 0, PT_TABLES - 1);
        if (down) ui->table_id = clampi(ui->table_id + 16, 0, PT_TABLES - 1);
        break;
    case PT_V_GROOVE:
        if (left) ui->groove_id = clampi(ui->groove_id - 1, 0, PT_GROOVES - 1);
        if (right) ui->groove_id = clampi(ui->groove_id + 1, 0, PT_GROOVES - 1);
        if (up) ui->groove_id = clampi(ui->groove_id - 16, 0, PT_GROOVES - 1);
        if (down) ui->groove_id = clampi(ui->groove_id + 16, 0, PT_GROOVES - 1);
        break;
    case PT_V_SCENE:
        if (up) ui->scene_id = clampi(ui->scene_id - 16, 0, PT_SCENES - 1);
        if (down) ui->scene_id = clampi(ui->scene_id + 16, 0, PT_SCENES - 1);
        break;
    default: break;
    }
}

/* ------------------------------------------------- instrument / project */

static void name_edit(char *name, int len, int *pos, uint32_t dir)
{
    static const char alpha[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.";
    int n = (int)sizeof alpha - 1, i, idx = 0;
    if (dir == PT_K_LEFT) { *pos = clampi(*pos - 1, 0, len - 1); return; }
    if (dir == PT_K_RIGHT) { *pos = clampi(*pos + 1, 0, len - 1); return; }
    for (i = 0; i < n; i++) if (alpha[i] == name[*pos]) idx = i;
    idx = wrapi(idx + (dir == PT_K_UP ? 1 : -1), n);
    name[*pos] = alpha[idx];
}

static void inst_edit(pt_ui_t *ui, pt_song_t *s, uint32_t dir, int clear)
{
    pt_instrument_t *in = &s->inst[ui->inst_id];
    int big = dir == PT_K_UP || dir == PT_K_DOWN, up = dir == PT_K_UP || dir == PT_K_RIGHT;
    int d = (up ? 1 : -1) * (big ? 16 : 1);
    in->used = 1;
    switch (ui->inst_cursor) {
    case PT_IC_NAME: if (clear) { int i; for (i = 0; i < PT_NAME_LEN; i++) in->name[i] = 0; } else name_edit(in->name, PT_NAME_LEN - 1, &ui->name_pos, dir); break;
    case PT_IC_TYPE:
        in->kind = clear ? PT_KIND_KEYS : (uint8_t)wrapi(in->kind + (up ? 1 : -1), PT_KIND_COUNT);
        if (in->kind == PT_KIND_DRUM) in->transp = 0;
        pt_inst_load_defaults(in, ui->inst_id);   /* DRUM, BASS: the engine's stock knobs, so the page shows what plays */
        break;
    case PT_IC_PRESET: in->preset = clear ? 0 : (uint8_t)wrapi(in->preset + d, 256); break;
    case PT_IC_VOLUME: in->volume = clear ? 0x64 : (uint8_t)clampi(in->volume + d, 0, 0x7F); break;
    case PT_IC_TRANSP: in->transp = clear ? 1 : !in->transp; break;
    case PT_IC_TIC: in->table_tic = clear ? 1 : (uint8_t)wrapi(in->table_tic + d, 256); break;
    case PT_IC_TABLE: in->table = clear ? (uint8_t)ui->inst_id : (uint8_t)wrapi(in->table + d, PT_TABLES); break;
    case PT_IC_MIDICH: in->midi_ch = clear ? 0 : (uint8_t)wrapi(in->midi_ch + (up ? 1 : -1), 16); break;
    default: {
        int p = ui->inst_cursor - PT_IC_PARAM0;
        if (p >= 0 && p < PT_INST_PARAMS) {
            in->param[p] = clear ? pt_inst_param_default(in->kind, ui->inst_id, p) : (uint8_t)clampi(in->param[p] + d, 0, 255);
            pt_snd_param(in->kind, ui->inst_id, p, in->param[p]);
        }
    }
    }
}

static void project_edit(pt_ui_t *ui, pt_song_t *s, uint32_t dir, int clear)
{
    int big = dir == PT_K_UP || dir == PT_K_DOWN, up = dir == PT_K_UP || dir == PT_K_RIGHT;
    int d = (up ? 1 : -1) * (big ? 10 : 1);
    switch (ui->project_cursor) {
    case PT_PR_TEMPO: pt_seq_set_bpm(&g_seq, clear ? 120 : clampi(s->bpm + d, PT_BPM_MIN, PT_BPM_MAX)); s->bpm = (uint16_t)(clear ? 120 : clampi(s->bpm + d, PT_BPM_MIN, PT_BPM_MAX)); break;
    case PT_PR_TRANSPOSE: s->transpose = clear ? 0 : (int8_t)clampi(s->transpose + (up ? 1 : -1) * (big ? 12 : 1), -48, 48); break;
    case PT_PR_GROOVE: s->groove = clear ? 0 : (uint8_t)clampi(s->groove + (up ? 1 : -1), 0, PT_GROOVES - 1); break;
    case PT_PR_QUANT: s->live_quantize = clear ? PT_QUANT_CHAIN_END : (uint8_t)wrapi(s->live_quantize + (up ? 1 : -1), 3); break;
    case PT_PR_NAME: if (clear) { int i; for (i = 0; i < PT_SONG_NAME_LEN; i++) s->name[i] = 0; } else name_edit(s->name, PT_SONG_NAME_LEN - 1, &ui->name_pos, dir); break;
    case PT_PR_SLOT: ui->save_slot = clear ? 0 : clampi(ui->save_slot + (up ? 1 : -1), 0, PT_SAVE_SLOTS - 1); break;
    case PT_PR_DEMO: ui->demo_pick = clear ? 0 : !ui->demo_pick; break;
    default: {
        int t = ui->project_cursor - PT_PR_KIND0;
        if (t >= 0 && t < PT_TRACKS) s->track_kind[t] = (uint8_t)(clear ? PT_KIND_KEYS : wrapi(s->track_kind[t] + (up ? 1 : -1), PT_KIND_COUNT));
    }
    }
}

/* ---------------------------------------------------------------- drums */

const uint8_t pt_drum_knob_param[PT_DRUM_KNOBS] = {0, 1, 2, 3, 5};   /* snd_drums.h DK_TUNE .. DK_SEND, no pan */

int pt_drum_pad_of(int inst) { return (inst < 32 ? inst : 31) % PT_DRUM_PADS; }

/* Slots that play the pad (pt_snd_note_on: slot mod 9, slots from 32 up clamp to 31). */
int pt_drum_inst_for_pad(const pt_song_t *s, int pad)
{
    int i;
    for (i = pad; i < 32; i += PT_DRUM_PADS)
        if (s->inst[i].used && s->inst[i].kind == PT_KIND_DRUM) return i;
    return -1;
}

int pt_drum_shown_pad(const pt_ui_t *ui, const pt_song_t *s)
{
    (void)s;
    return ui->drum_pad >= 0 ? ui->drum_pad : pt_drum_pad_of(ui->inst_id);
}

/* The instrument each step plays: its own I column, else the one above it (an empty I keeps the
 * track's instrument); before the first I the phrase's first one stands in for the track's. */
static void phrase_eff_inst(const pt_phrase_t *ph, uint8_t eff[PT_STEPS])
{
    int r;
    uint8_t carry = PT_NONE;
    for (r = 0; r < PT_STEPS && carry == PT_NONE; r++) carry = ph->step[r].inst;
    for (r = 0; r < PT_STEPS; r++) {
        if (ph->step[r].inst != PT_NONE) carry = ph->step[r].inst;
        eff[r] = carry;
    }
}

void pt_drum_steps(const pt_song_t *s, int phrase, int pad, uint8_t out[PT_STEPS])
{
    const pt_phrase_t *ph = &s->phrase[phrase];
    uint8_t eff[PT_STEPS];
    int r;
    phrase_eff_inst(ph, eff);
    for (r = 0; r < PT_STEPS; r++) {
        uint8_t e = eff[r];
        if (!PT_NOTE_IS_PITCH(ph->step[r].note)) out[r] = 0;
        else out[r] = (e != PT_NONE && s->inst[e].kind == PT_KIND_DRUM && pt_drum_pad_of(e) == pad) ? 1 : 2;
    }
}

/* ---- the kit: every pad on its own DRUM track ----
 * The DRUMS page is a drum machine over the song row and chain position it was opened at
 * (ui->song_row, ui->chain_pos): each DRUM track plays one phrase there, and a pad's hits go to the
 * track that already holds that pad, so a snare never replaces a kick (2026-10-21; before, the page
 * edited one phrase and every pad fought for its steps). */

int pt_kit_phrase(const pt_song_t *s, const pt_ui_t *ui, int track)
{
    uint8_t c = s->song[ui->song_row][track], p;
    if (c == PT_NONE) return -1;
    p = s->chain[c].phrase[ui->chain_pos];
    return p == PT_NONE ? -1 : p;
}

static int phrase_pad_at(const pt_song_t *s, int phrase, int step, int pad)
{
    uint8_t eff[PT_STEPS], e;
    const pt_phrase_t *ph = &s->phrase[phrase];
    if (!PT_NOTE_IS_PITCH(ph->step[step].note)) return 0;
    phrase_eff_inst(ph, eff);
    e = eff[step];
    return e != PT_NONE && s->inst[e].kind == PT_KIND_DRUM && pt_drum_pad_of(e) == pad;
}

static int phrase_has_pad(const pt_song_t *s, int phrase, int pad)
{
    int r;
    for (r = 0; r < PT_STEPS; r++) if (phrase_pad_at(s, phrase, r, pad)) return 1;
    return 0;
}

static int phrase_has_notes(const pt_song_t *s, int phrase)
{
    int r;
    for (r = 0; r < PT_STEPS; r++) if (PT_NOTE_IS_PITCH(s->phrase[phrase].step[r].note)) return 1;
    return 0;
}

int pt_kit_home(const pt_song_t *s, const pt_ui_t *ui, int pad)
{
    int t, p;
    for (t = 0; t < PT_TRACKS; t++) {
        if (s->track_kind[t] != PT_KIND_DRUM) continue;
        p = pt_kit_phrase(s, ui, t);
        if (p >= 0 && phrase_has_pad(s, p, pad)) return t;
    }
    return -1;
}

/* Give the track a phrase at the kit's row and chain position: a new chain for an empty cell, a new
 * phrase for an empty chain slot, repeated back to the first empty slot so the chain reaches it.
 * The phrase id, or -1 when the song has no free chain or phrase. */
static int kit_make_phrase(pt_song_t *s, const pt_ui_t *ui, int track)
{
    uint8_t *cell = &s->song[ui->song_row][track];
    int c, p, i;
    p = pt_song_find_free_phrase(s);
    if (p < 0) return -1;
    if (*cell == PT_NONE) {
        c = pt_song_find_free_chain(s);
        if (c < 0) return -1;
        *cell = (uint8_t)c;
    }
    c = *cell;
    for (i = 0; i <= ui->chain_pos; i++)
        if (s->chain[c].phrase[i] == PT_NONE) s->chain[c].phrase[i] = (uint8_t)p;
    return p;                                   /* used from now on: the chain points at it */
}

/* A track for a pad's first hit at this step: the first DRUM track with no notes in its phrase
 * here (an empty cell gets a chain and a phrase), else the first with nothing on that step. -1
 * when every drum track is taken there. */
static int kit_place(pt_ui_t *ui, pt_song_t *s, int step)
{
    int t, p;
    for (t = 0; t < PT_TRACKS; t++) {
        if (s->track_kind[t] != PT_KIND_DRUM) continue;
        p = pt_kit_phrase(s, ui, t);
        if (p < 0) { if (kit_make_phrase(s, ui, t) >= 0) return t; else continue; }
        if (!phrase_has_notes(s, p)) return t;
    }
    for (t = 0; t < PT_TRACKS; t++) {
        if (s->track_kind[t] != PT_KIND_DRUM) continue;
        p = pt_kit_phrase(s, ui, t);
        if (p >= 0 && !PT_NOTE_IS_PITCH(s->phrase[p].step[step].note)) return t;
    }
    return -1;
}

void pt_drum_kit_steps(const pt_song_t *s, const pt_ui_t *ui, int pad, uint8_t out[PT_STEPS])
{
    int t, r, p, home = pt_kit_home(s, ui, pad);
    for (r = 0; r < PT_STEPS; r++) out[r] = 0;
    for (t = 0; t < PT_TRACKS; t++) {
        if (s->track_kind[t] != PT_KIND_DRUM) continue;
        p = pt_kit_phrase(s, ui, t);
        if (p < 0) continue;
        for (r = 0; r < PT_STEPS; r++) if (phrase_pad_at(s, p, r, pad)) out[r] = 1;
    }
    if (home >= 0) {
        p = pt_kit_phrase(s, ui, home);
        for (r = 0; r < PT_STEPS; r++)
            if (!out[r] && PT_NOTE_IS_PITCH(s->phrase[p].step[r].note)) out[r] = 2;
    }
}

/* The instrument to edit for the pad on screen; a pad without one gets a fresh DRUM slot that
 * plays it (slot mod 9 = pad), named after it, at the engine's stock knobs. -1 when all four
 * slots for that pad are taken by other kinds. */
static int drum_target(pt_ui_t *ui, pt_song_t *s)
{
    int i, pad = ui->drum_pad;
    if (pad < 0) return ui->inst_id;
    for (i = pad; i < 32; i += PT_DRUM_PADS) {
        pt_instrument_t *in = &s->inst[i];
        if (in->used) continue;
        str_copy(in->name, pt_drum_pad_name(pad), PT_NAME_LEN);
        in->kind = PT_KIND_DRUM; in->transp = 0; in->used = 1; in->table = (uint8_t)i;
        pt_inst_load_defaults(in, i);
        ui->inst_id = i; ui->drum_pad = -1;
        pt_app_message("NEW DRUM INSTRUMENT");
        return i;
    }
    pt_app_message("NO FREE SLOT FOR THIS PAD");
    return -1;
}

static void drum_pick(pt_ui_t *ui, pt_song_t *s, int pad)
{
    int inst;
    pad = wrapi(pad, PT_DRUM_PADS);
    inst = pt_drum_inst_for_pad(s, pad);
    if (inst >= 0) { ui->inst_id = inst; ui->drum_pad = -1; }
    else ui->drum_pad = pad;
}

/* Steps after a changed one that leave I empty keep the instrument they played before (it is
 * written in), so a hit landing before them cannot change their drum. */
static void keep_insts_after(pt_phrase_t *ph, int step)
{
    uint8_t eff[PT_STEPS];
    int r;
    phrase_eff_inst(ph, eff);
    for (r = step + 1; r < PT_STEPS && ph->step[r].inst == PT_NONE; r++)
        if (PT_NOTE_IS_PITCH(ph->step[r].note)) ph->step[r].inst = eff[r];
}

/* A on a step: the pad's hit on or off, as a real note in the kit (so it saves and plays). On: into
 * the pad's own track (pt_kit_home, else kit_place finds or makes one); when every drum track is
 * taken on that step it lands on the page's phrase and replaces what sits there. Off: from the
 * track that holds it. */
static void drum_toggle(pt_ui_t *ui, pt_song_t *s, int step)
{
    uint8_t state[PT_STEPS];
    int pad = pt_drum_shown_pad(ui, s), inst, t, p = -1, track = -1;
    char m[32], b[4];
    pt_drum_kit_steps(s, ui, pad, state);
    m[0] = 0;
    str_copy(m, pt_drum_pad_name(pad), 8);
    if (state[step] == 1) {
        for (t = 0; t < PT_TRACKS && p < 0; t++) {
            if (s->track_kind[t] != PT_KIND_DRUM) continue;
            p = pt_kit_phrase(s, ui, t);
            if (p >= 0 && phrase_pad_at(s, p, step, pad)) track = t; else p = -1;
        }
        if (p < 0) return;
        keep_insts_after(&s->phrase[p], step);
        s->phrase[p].step[step].note = PT_NOTE_NONE; s->phrase[p].step[step].vel = PT_NONE; s->phrase[p].step[step].inst = PT_NONE;
        str_copy(m + strlen_(m), " OFF", 8);
    } else {
        if ((inst = drum_target(ui, s)) < 0) return;
        track = pt_kit_home(s, ui, pad);
        if (track < 0 && state[step] == 0) track = kit_place(ui, s, step);
        if (track >= 0) p = pt_kit_phrase(s, ui, track);
        if (p < 0) { p = pt_kit_phrase(s, ui, ui->track); track = -1; }   /* no room: the page's own track, replacing */
        if (p < 0) p = ui->phrase_id;
        keep_insts_after(&s->phrase[p], step);
        if (PT_NOTE_IS_PITCH(s->phrase[p].step[step].note)) str_copy(m + strlen_(m), " REPLACES A NOTE", 20);
        else if (track >= 0) { str_copy(m + strlen_(m), " ON T", 8); b[0] = (char)('1' + track); b[1] = 0; str_copy(m + strlen_(m), b, 4); }
        else str_copy(m + strlen_(m), " ON", 8);
        s->phrase[p].step[step].note = PT_NOTE_FROM_MIDI(pt_drum_pad_note(pad));
        s->phrase[p].step[step].vel = ui->last_vel != PT_NONE ? ui->last_vel : PT_VEL_DEFAULT;
        s->phrase[p].step[step].inst = (uint8_t)inst;
    }
    pt_app_message(m);
}

/* DRUMS keys. UP / DOWN pick the row (pads, steps, knobs), LEFT / RIGHT move along it (on the
 * pads row that picks the drum). A on a step toggles the hit, A on a pad plays it, A + direction
 * on a knob turns it (through inst_edit, so it saves and reaches the engine), A + B on a knob
 * resets it, on a step removes the hit. L1 (or X) tap / R1: previous / next drum, as B + LEFT /
 * RIGHT; B + UP / DOWN: previous / next phrase in the chain. Returns 0 to leave a key to the
 * tracker (B tap to the list, SHIFT combos, Start). */
static int drums_input(pt_ui_t *ui, pt_song_t *s)
{
    uint32_t p = ui->pressed, h = ui->held, r = ui->released, dir = p & PT_K_DIRS;
    int pad = pt_drum_shown_pad(ui, s), inst;
    if (p & PT_K_GROUP) { drum_pick(ui, s, pad + 1); return 1; }
    if ((r & PT_K_SHIFT) && !ui->shift_used && !(h & (PT_K_EDIT | PT_K_OPTION))) { drum_pick(ui, s, pad - 1); return 1; }
    if (h & PT_K_SHIFT) return 0;
    if ((h & PT_K_OPTION) && dir) {
        ui->option_used = 1;
        if (dir & (PT_K_LEFT | PT_K_RIGHT)) drum_pick(ui, s, pad + (dir == PT_K_RIGHT ? 1 : -1));
        else {
            int c = ui->chain_pos + (dir == PT_K_UP ? -1 : 1);
            if (c >= 0 && c < PT_CHAIN_LEN && s->chain[ui->chain_id].phrase[c] != PT_NONE) { ui->chain_pos = c; ui->phrase_id = s->chain[ui->chain_id].phrase[c]; }
        }
        return 1;
    }
    if (((p & PT_K_EDIT) && (h & PT_K_OPTION)) || ((p & PT_K_OPTION) && (h & PT_K_EDIT))) {
        ui->edit_used = 1; ui->option_used = 1;
        if (ui->drum_row == PT_DR_KNOBS && (inst = drum_target(ui, s)) >= 0) {
            ui->inst_cursor = PT_IC_PARAM0 + pt_drum_knob_param[ui->drum_knob];
            inst_edit(ui, s, 0, 1);
        } else if (ui->drum_row == PT_DR_STEPS) {
            uint8_t st[PT_STEPS];
            pt_drum_kit_steps(s, ui, pad, st);
            if (st[ui->drum_step] == 1) drum_toggle(ui, s, ui->drum_step);
        }
        return 1;
    }
    if ((h & PT_K_EDIT) && dir) {
        ui->edit_used = 1;
        if (ui->drum_row == PT_DR_KNOBS && (inst = drum_target(ui, s)) >= 0) {
            ui->inst_cursor = PT_IC_PARAM0 + pt_drum_knob_param[ui->drum_knob];
            inst_edit(ui, s, dir, 0);
        }
        return 1;
    }
    if (dir && !(h & (PT_K_EDIT | PT_K_OPTION))) {
        int d = dir == PT_K_RIGHT ? 1 : dir == PT_K_LEFT ? -1 : 0;
        if (dir == PT_K_UP) ui->drum_row = clampi(ui->drum_row - 1, 0, PT_DR_KNOBS);
        if (dir == PT_K_DOWN) ui->drum_row = clampi(ui->drum_row + 1, 0, PT_DR_KNOBS);
        if (d && ui->drum_row == PT_DR_PADS) drum_pick(ui, s, pad + d);
        if (d && ui->drum_row == PT_DR_STEPS) ui->drum_step = clampi(ui->drum_step + d, 0, PT_STEPS - 1);
        if (d && ui->drum_row == PT_DR_KNOBS) ui->drum_knob = clampi(ui->drum_knob + d, 0, PT_DRUM_KNOBS - 1);
        return 1;
    }
    if ((r & PT_K_EDIT) && !ui->edit_used) {
        if (ui->drum_row == PT_DR_STEPS) drum_toggle(ui, s, ui->drum_step);
        else if (ui->drum_row == PT_DR_PADS && ui->drum_pad < 0) pt_seq_preview(&g_seq, ui->track, ui->inst_id, pt_drum_pad_note(pad), 0x64);
        return 1;
    }
    return 0;
}

/* ----------------------------------------------------------------- bass */

/* snd_bass.h: wave, sub, glide, then cutoff, res, env, decay, drive, level */
const uint8_t pt_bass_item_param[PT_BASS_ITEMS] = {6, 5, 4, 0, 1, 2, 3, 7, 8};

/* BASS keys: LEFT / RIGHT along the row, UP / DOWN between the switches and the knobs, A on a
 * switch flips it (wave SAW 00 / SQR 80, sub off / stock, glide off / 60), A + direction turns
 * whatever is picked by 1 or 16, A + B puts it back to stock. All through inst_edit, so it saves
 * and reaches the engine. Returns 0 to leave a key to the tracker (B tap, A + Start, SHIFT). */
static int bass_input(pt_ui_t *ui, pt_song_t *s)
{
    uint32_t p = ui->pressed, h = ui->held, r = ui->released, dir = p & PT_K_DIRS;
    int it = clampi(ui->bass_item, 0, PT_BASS_ITEMS - 1), sw = it < PT_BASS_SWITCHES;
    pt_instrument_t *in = &s->inst[ui->inst_id];
    if (h & PT_K_SHIFT) return 0;
    ui->inst_cursor = PT_IC_PARAM0 + pt_bass_item_param[it];
    if (((p & PT_K_EDIT) && (h & PT_K_OPTION)) || ((p & PT_K_OPTION) && (h & PT_K_EDIT))) {
        ui->edit_used = 1; ui->option_used = 1;
        inst_edit(ui, s, 0, 1);
        return 1;
    }
    if ((h & PT_K_EDIT) && dir) { ui->edit_used = 1; inst_edit(ui, s, dir, 0); return 1; }
    if (dir && !(h & (PT_K_EDIT | PT_K_OPTION))) {
        if (dir == PT_K_LEFT) it = sw ? clampi(it - 1, 0, PT_BASS_SWITCHES - 1) : clampi(it - 1, PT_BASS_SWITCHES, PT_BASS_ITEMS - 1);
        if (dir == PT_K_RIGHT) it = sw ? clampi(it + 1, 0, PT_BASS_SWITCHES - 1) : clampi(it + 1, PT_BASS_SWITCHES, PT_BASS_ITEMS - 1);
        if (dir == PT_K_UP && !sw) it = clampi((it - PT_BASS_SWITCHES) / 2, 0, PT_BASS_SWITCHES - 1);
        if (dir == PT_K_DOWN && sw) it = PT_BASS_SWITCHES + it * 2;
        ui->bass_item = it;
        ui->inst_cursor = PT_IC_PARAM0 + pt_bass_item_param[it];
        return 1;
    }
    if ((r & PT_K_EDIT) && !ui->edit_used && sw) {
        int pp = pt_bass_item_param[it];
        uint8_t v = in->param[pp];
        if (it == 0) v = v < 0x60 ? 0x80 : 0x00;
        else if (it == 1) v = v ? 0 : pt_inst_param_default(PT_KIND_BASS, ui->inst_id, pp);
        else v = v ? 0 : 0x60;
        in->param[pp] = v;
        pt_snd_param(in->kind, ui->inst_id, pp, v);
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- mixer */

/* The faders live in the song (saved) and reach the engine as PT_PARAM_TRACK_VOL. */
static void mixer_to_snd(const pt_song_t *s)
{
    int t;
    for (t = 0; t < PT_TRACKS; t++) pt_snd_param(s->track_kind[t], t, PT_PARAM_TRACK_VOL, s->track_vol[t]);
}

/* The master knobs live in the song (saved, format 4) and reach the engines through
 * pt_snd_master_set (knob = byte / 255): all of them at init, NEW, LOAD and DEMO. */
static void master_to_snd(const pt_song_t *s)
{
    int i;
    for (i = 0; i < PT_MK_COUNT; i++) pt_snd_master_set(i, s->master[i] / 255.f);
}

/* The MIXER's master page (RIGHT past T8): UP / DOWN pick the knob, A + LEFT / RIGHT move it by
 * 1, A + UP / DOWN by 16, A then B (or B then A) puts the shipped byte back, LEFT returns to T8.
 * Every change writes the song and reaches the engine at once. */
static void master_input(pt_ui_t *ui, pt_song_t *s)
{
    uint32_t p = ui->pressed, h = ui->held, dir = p & PT_K_DIRS;
    int k = clampi(ui->master_cursor, 0, PT_MK_COUNT - 1), changed = 0;
    char m[PT_MSG_LEN];
    ui->master_cursor = k;
    if (((p & PT_K_OPTION) && (h & PT_K_EDIT)) || ((p & PT_K_EDIT) && (h & PT_K_OPTION))) {
        s->master[k] = pt_master_default_byte(k);
        ui->edit_used = 1; ui->option_used = 1;
        changed = 1;
    } else if ((h & PT_K_EDIT) && dir) {
        int d = dir == PT_K_UP ? 16 : dir == PT_K_DOWN ? -16 : dir == PT_K_RIGHT ? 1 : -1;
        s->master[k] = (uint8_t)clampi(s->master[k] + d, 0, 255);
        ui->edit_used = 1;
        changed = 1;
    } else if (dir && !(h & (PT_K_EDIT | PT_K_OPTION | PT_K_SHIFT))) {
        if (dir == PT_K_UP) ui->master_cursor = clampi(k - 1, 0, PT_MK_COUNT - 1);
        if (dir == PT_K_DOWN) ui->master_cursor = clampi(k + 1, 0, PT_MK_COUNT - 1);
        if (dir == PT_K_LEFT) { ui->mixer_page = 0; ui->track = PT_TRACKS - 1; }
        ui->dirty = 1;
    }
    if (changed) {
        pt_snd_master_set(k, s->master[k] / 255.f);
        m[0] = 0;
        str_copy(m, pt_master_label(k), 16);
        str_copy(m + strlen_(m), " ", 2);
        pt_hex2(s->master[k], m + strlen_(m));
        if (s->master[k] == pt_master_default_byte(k)) str_copy(m + strlen_(m), "  DEFAULT", 10);
        pt_app_message(m);
    }
}

/* MIXER keys: the d-pad picks the strip (the current track), A + direction moves its fader
 * (left / right 1, up / down 16), A then B mutes, B then A solos (both latch: same combo again
 * undoes it). The tracker's B+L1 / B+Start hold mutes still work on the strip (handled before).
 * RIGHT past T8 opens the master page (master_input). */
static void mixer_input(pt_ui_t *ui, pt_song_t *s)
{
    pt_seq_t *q = &g_seq;
    uint32_t p = ui->pressed, h = ui->held, dir = p & PT_K_DIRS;
    int t = ui->track;
    char m[24];
    if (ui->mixer_page) { master_input(ui, s); return; }
    if ((p & PT_K_OPTION) && (h & PT_K_EDIT)) {
        pt_seq_set_mute(q, t, !q->t[t].mute);
        ui->edit_used = 1; ui->option_used = 1;
        pt_app_message(q->t[t].mute ? "UNMUTED" : "MUTED");
        return;
    }
    if ((p & PT_K_EDIT) && (h & PT_K_OPTION)) {
        pt_seq_set_solo(q, t, !q->t[t].solo);
        ui->edit_used = 1; ui->option_used = 1;
        pt_app_message(q->t[t].solo ? "SOLO OFF" : "SOLO");
        return;
    }
    if ((h & PT_K_EDIT) && dir) {
        int d = dir == PT_K_UP ? 16 : dir == PT_K_DOWN ? -16 : dir == PT_K_RIGHT ? 1 : -1;
        s->track_vol[t] = (uint8_t)clampi(s->track_vol[t] + d, 0, 255);
        pt_snd_param(s->track_kind[t], t, PT_PARAM_TRACK_VOL, s->track_vol[t]);
        ui->edit_used = 1;
        m[0] = 'T'; m[1] = (char)('1' + t); m[2] = 0;
        str_copy(m + 2, " FADER ", 8);
        pt_hex2(s->track_vol[t], m + 9);
        str_copy(m + 11, s->track_vol[t] == PT_TRACK_VOL_UNITY ? "  0 DB" : "", 8);
        pt_app_message(m);
        return;
    }
    if (dir && !(h & (PT_K_EDIT | PT_K_OPTION | PT_K_SHIFT))) {
        if (dir == PT_K_LEFT) ui->track = clampi(t - 1, 0, PT_TRACKS - 1);
        if (dir == PT_K_RIGHT) {
            if (t >= PT_TRACKS - 1) { ui->mixer_page = 1; ui->dirty = 1; }   /* past T8: the master page */
            else ui->track = t + 1;
        }
    }
}

/* The engines keep their own knob values and only hear the song's on an edit or a P command.
 * The hardware synth has no preset of its own, so a loaded song's SYNTH instruments push their
 * 16 knobs straight away (the demo LEAD's are the engine defaults, so nothing changes for it). */
/* Every instrument's 16 parameter bytes to its engine, at init, NEW and LOAD. Until 2026-10-21
 * only SYNTH was pushed, so a song's knobs played at the engines' stock values until one was
 * touched on the device. KEYS and SAMPLE got stock byte tables the same day (song.c); an
 * instrument whose bytes are all zero (a save from before) is skipped, because zeros put the
 * EPIANO on the CPU keys engine (ENG 0), which cost the whole audio budget (build ba3683f). */
static void inst_params_to_snd(const pt_song_t *s)
{
    int i, p;
    for (i = 0; i < PT_INSTRUMENTS; i++) {
        int kind = s->inst[i].kind;
        int any = 0;
        if (!s->inst[i].used || kind == PT_KIND_MIDI_OUT || kind >= PT_KIND_COUNT) continue;
        for (p = 0; p < PT_INST_PARAMS; p++) any |= s->inst[i].param[p];
        if (!any) continue;   /* never set (an old save's keys or sample): the engine keeps its stock values */
        for (p = 0; p < PT_INST_PARAMS; p++) pt_snd_param(kind, i, p, s->inst[i].param[p]);
    }
}

static void project_action(pt_ui_t *ui, pt_song_t *s, int double_tap)
{
    switch (ui->project_cursor) {
    case PT_PR_SAVE:
        pt_app_message(pt_song_save_slot(s, ui->save_slot) == 0 ? "SAVED" : "SAVE FAILED");
        break;
    case PT_PR_LOAD:
        if (!double_tap) { pt_app_message("DOUBLE TAP A TO LOAD"); break; }
        pt_seq_stop(&g_seq);
        pt_app_message(pt_song_load_slot(s, ui->save_slot) == 0 ? "LOADED" : "LOAD FAILED (EMPTY SLOT?)");
        inst_params_to_snd(s);
        mixer_to_snd(s);
        master_to_snd(s);
        break;
    case PT_PR_NEW:
        if (!double_tap) { pt_app_message("DOUBLE TAP A FOR A NEW SONG"); break; }
        pt_seq_stop(&g_seq);
        pt_song_init(s);
        mixer_to_snd(s);
        master_to_snd(s);
        pt_app_message("NEW SONG");
        break;
    case PT_PR_DEMO:
        if (!double_tap) { pt_app_message("DOUBLE TAP A TO LOAD THE DEMO"); break; }
        pt_seq_stop(&g_seq);
        if (ui->demo_pick) pt_song_mixcheck(s); else pt_song_demo(s);
        inst_params_to_snd(s);
        mixer_to_snd(s);
        master_to_snd(s);
        pt_app_message("DEMO LOADED");
        break;
    default: break;
    }
}

/* ------------------------------------------------------------ transport */

static void play_pressed(pt_ui_t *ui, pt_song_t *s)
{
    pt_seq_t *q = &g_seq;
    if (ui->held & PT_K_SHIFT) {               /* SHIFT+PLAY: all tracks from the song cursor */
        if (q->playing) pt_seq_stop(q); else pt_seq_play_song(q, ui->song_row);
        ui->shift_used = 1;
        return;
    }
    switch (ui->view) {
    case PT_V_SONG:
        if (ui->live) {
            if (ui->held & PT_K_LEFT) pt_seq_cue_row(q, ui->song_row);
            else pt_seq_cue_track(q, ui->track, ui->song_row);
        } else if (q->playing) {
            if (ui->held & PT_K_LEFT) pt_seq_cue_row(q, ui->song_row);
            else pt_seq_stop(q);
        } else pt_seq_play_song(q, ui->song_row);
        break;
    case PT_V_CHAIN:
        if (q->playing) pt_seq_stop(q); else pt_seq_play_chain(q, ui->track, ui->chain_id);
        break;
    case PT_V_PHRASE: case PT_V_INSTRUMENT: case PT_V_TABLE: case PT_V_GROOVE:
        if (ui->view == PT_V_INSTRUMENT && (ui->held & PT_K_EDIT)) {
            pt_seq_preview(q, ui->track, ui->inst_id, 60, 0x64);
            ui->edit_used = 1;
            break;
        }
        if (q->playing) pt_seq_stop(q); else pt_seq_play_phrase(q, ui->track, ui->phrase_id);
        break;
    case PT_V_SCENE:
        pt_seq_cue_scene(q, ui->scene_id);
        pt_app_message("SCENE CUED");
        break;
    default:
        if (q->playing) pt_seq_stop(q); else pt_seq_play_song(q, ui->song_row);
        break;
    }
}

/* ----------------------------------------------------------- perform */

static void perform_input(pt_ui_t *ui, pt_song_t *s)
{
    pt_seq_t *q = &g_seq;
    uint32_t p = ui->pressed, h = ui->held;
    int t;
    (void)s;
    /* Y: throws (handled continuously in tick), so swallow the d-pad */
    if (h & PT_K_THROW) return;
    /* R1 + something: group mutes */
    if (h & PT_K_GROUP) {
        int kind = -1;
        if (p & PT_K_UP) kind = PT_KIND_DRUM;
        if (p & PT_K_DOWN) kind = PT_KIND_BASS;
        if (p & PT_K_LEFT) kind = PT_KIND_KEYS;
        if (p & PT_K_RIGHT) kind = PT_KIND_SAMPLE;
        if (p & PT_K_EDIT) kind = PT_KIND_SYNTH;
        if (p & PT_K_OPTION) kind = PT_KIND_MIDI_OUT;
        if (p & PT_K_SHIFT) { ui->group_mask = 0; pt_seq_set_group_mask(q, 0); pt_app_message("ALL GROUPS OPEN"); }
        if (kind >= 0) {
            ui->group_mask ^= (uint8_t)(1u << kind);
            pt_seq_set_group_mask(q, ui->group_mask);
            pt_app_message((ui->group_mask >> kind) & 1 ? "GROUP MUTED" : "GROUP OPEN");
        }
        return;
    }
    /* Select + UP/DOWN: previous / next scene, cued */
    if (h & PT_K_SELECT) {
        if (p & (PT_K_UP | PT_K_DOWN)) {
            int i, dir = (p & PT_K_UP) ? -1 : 1, found = -1;
            for (i = 1; i <= PT_SCENES; i++) {
                int sc = wrapi(ui->scene_id + dir * i, PT_SCENES);
                if (s->scene[sc].used) { found = sc; break; }
            }
            if (found >= 0) {
                ui->scene_id = found;
                ui->song_row = s->scene[found].song_row;
                pt_seq_cue_scene(q, found);
                pt_app_message("SCENE CUED");
            } else pt_app_message("NO SCENES: MAKE ONE IN THE SCENE VIEW");
        }
        return;
    }
    /* M8 live mode mutes: OPTION then SHIFT = mute, OPTION then PLAY = solo */
    if ((h & PT_K_OPTION) && (p & PT_K_SHIFT) && (h & PT_K_PLAY)) { pt_seq_clear_mutes(q); pt_app_message("MUTES CLEARED"); return; }
    if ((h & PT_K_OPTION) && (h & PT_K_SHIFT) && (p & PT_K_PLAY)) { pt_seq_clear_mutes(q); ui->hold_mute_track = -1; ui->hold_solo_track = -1; pt_app_message("MUTES CLEARED"); return; }
    if ((h & PT_K_OPTION) && (p & PT_K_SHIFT)) { ui->hold_mute_track = ui->track; pt_seq_set_mute(q, ui->track, 1); return; }
    if ((h & PT_K_OPTION) && (p & PT_K_PLAY)) { ui->hold_solo_track = ui->track; pt_seq_set_solo(q, ui->track, 1); return; }
    if ((h & PT_K_OPTION) && (p & (PT_K_LEFT | PT_K_RIGHT))) {
        for (t = 0; t < PT_TRACKS; t++) pt_seq_set_solo(q, t, (p & PT_K_LEFT) ? t <= ui->track : t >= ui->track);
        pt_app_message((p & PT_K_LEFT) ? "SOLO LEFT" : "SOLO RIGHT");
        return;
    }
    if ((h & PT_K_OPTION) && (p & (PT_K_UP | PT_K_DOWN))) {
        ui->song_row = clampi(ui->song_row + ((p & PT_K_UP) ? -16 : 16), 0, PT_SONG_ROWS - 1);
        return;
    }
    if (h & PT_K_OPTION) return;
    /* PLAY: cue the chain under the cursor; LEFT+PLAY cues the whole row */
    if (p & PT_K_PLAY) {
        if (h & PT_K_LEFT) { pt_seq_cue_row(q, ui->song_row); pt_app_message("ROW CUED"); }
        else { pt_seq_cue_track(q, ui->track, ui->song_row); }
        return;
    }
    /* A alone: cue the row (one button scene launch) */
    if (p & PT_K_EDIT) { pt_seq_cue_row(q, ui->song_row); pt_app_message("ROW CUED"); return; }
    if (h & PT_K_SHIFT) return; /* SHIFT+dir handled by the caller */
    if (p & PT_K_UP) ui->song_row = clampi(ui->song_row - 1, 0, PT_SONG_ROWS - 1);
    if (p & PT_K_DOWN) ui->song_row = clampi(ui->song_row + 1, 0, PT_SONG_ROWS - 1);
    if (p & PT_K_LEFT) ui->track = clampi(ui->track - 1, 0, PT_TRACKS - 1);
    if (p & PT_K_RIGHT) ui->track = clampi(ui->track + 1, 0, PT_TRACKS - 1);
}

/* ------------------------------------------------------------ main input */

static void handle_input(pt_ui_t *ui, pt_song_t *s)
{
    pt_seq_t *q = &g_seq;
    uint32_t p = ui->pressed, h = ui->held, r = ui->released;
    uint32_t dir = p & PT_K_DIRS;
    int grid = is_grid_view(ui->view);

    if (p || r) ui->dirty = 1;

    /* hold mute / solo release logic (release OPTION first = latch) */
    if (ui->hold_mute_track >= 0) {
        if (r & PT_K_OPTION) ui->hold_mute_track = -1;                    /* latched */
        else if (r & PT_K_SHIFT) { pt_seq_set_mute(q, ui->hold_mute_track, 0); ui->hold_mute_track = -1; }
    }
    if (ui->hold_solo_track >= 0) {
        if (r & PT_K_OPTION) ui->hold_solo_track = -1;
        else if (r & PT_K_PLAY) { pt_seq_set_solo(q, ui->hold_solo_track, 0); ui->hold_solo_track = -1; }
    }

    /* Select + Start: performance toggle from anywhere */
    if (((p & PT_K_SELECT) && (h & PT_K_PLAY)) || ((p & PT_K_PLAY) && (h & PT_K_SELECT))) {
        toggle_perform(ui, s);
        ui->play_used = 1;
        return;
    }
    /* SHIFT + direction: view navigation */
    if ((h & PT_K_SHIFT) && dir && !(h & PT_K_OPTION) && !(h & PT_K_EDIT)) {
        navigate(ui, s, dir);
        ui->shift_used = 1;
        return;
    }
    if (ui->view == PT_V_PERFORM) { perform_input(ui, s); return; }

    if ((p & PT_K_SELECT) && !(h & PT_K_PLAY)) { select_ring(ui, s); return; }

    /* mutes / solos: OPTION held first */
    if ((h & PT_K_OPTION) && (h & PT_K_SHIFT) && (p & PT_K_PLAY)) {
        pt_seq_clear_mutes(q); ui->hold_mute_track = -1; ui->hold_solo_track = -1;
        ui->option_used = 1; ui->shift_used = 1; ui->play_used = 1;
        pt_app_message("MUTES CLEARED");
        return;
    }
    if ((h & PT_K_OPTION) && (p & PT_K_SHIFT) && !ui->sel_on) {
        ui->hold_mute_track = ui->track;
        pt_seq_set_mute(q, ui->track, 1);
        ui->option_used = 1; ui->shift_used = 1;
        return;
    }
    if ((h & PT_K_OPTION) && (p & PT_K_PLAY)) {
        ui->hold_solo_track = ui->track;
        pt_seq_set_solo(q, ui->track, 1);
        ui->option_used = 1; ui->play_used = 1;
        return;
    }

    /* SHIFT then OPTION: selection mode */
    if ((h & PT_K_SHIFT) && (p & PT_K_OPTION)) {
        if (grid) {
            if (!ui->sel_on) { ui->sel_on = 1; ui->sel_r0 = *cur_row(ui); ui->sel_c0 = *cur_col(ui); ui->sel_fresh = 1; pt_app_message("SELECT: MOVE, THEN B COPY / A CLONE"); }
            else { ui->sel_on = 0; pt_app_message("SELECTION OFF"); }
        } else if (ui->view == PT_V_INSTRUMENT) {
            ui->clip_view = PT_V_INSTRUMENT; ui->clip_rows = 1;
            copy_bytes(ui->clip[0], &s->inst[ui->inst_id].param, PT_INST_PARAMS);
            ui->clip[1][0] = s->inst[ui->inst_id].kind; ui->clip[1][1] = s->inst[ui->inst_id].preset;
            pt_app_message("INSTRUMENT COPIED");
        }
        ui->shift_used = 1; ui->option_used = 1;
        return;
    }

    /* PLAY */
    if (p & PT_K_PLAY) { play_pressed(ui, s); ui->play_used = 1; return; }

    if (ui->view == PT_V_MIXER) { mixer_input(ui, s); return; }
    if (pt_page(ui, s) == PT_PAGE_DRUMS && drums_input(ui, s)) return;
    if (pt_page(ui, s) == PT_PAGE_BASS && bass_input(ui, s)) return;

    /* EDIT + OPTION: cut / delete / default */
    if (((p & PT_K_EDIT) && (h & PT_K_OPTION)) || ((p & PT_K_OPTION) && (h & PT_K_EDIT))) {
        ui->edit_used = 1; ui->option_used = 1;
        if (grid) {
            if (ui->sel_on) sel_copy(ui, s, 1);
            else { cell_t c; if (cell_at(ui, s, *cur_row(ui), *cur_col(ui), &c)) cell_clear(ui, &c); }
        } else if (ui->view == PT_V_INSTRUMENT) inst_edit(ui, s, 0, 1);
        else if (ui->view == PT_V_PROJECT) project_edit(ui, s, 0, 1);
        return;
    }

    /* EDIT + direction: nudge */
    if ((h & PT_K_EDIT) && dir) {
        int d = (dir & (PT_K_UP | PT_K_RIGHT)) ? 1 : -1;
        if (dir & (PT_K_UP | PT_K_DOWN)) d *= 2;
        ui->edit_used = 1;
        if (grid) {
            if (ui->sel_on) sel_nudge(ui, s, d);
            else { cell_t c; if (cell_at(ui, s, *cur_row(ui), *cur_col(ui), &c)) cell_nudge(ui, s, *cur_row(ui), &c, d); }
        } else if (ui->view == PT_V_INSTRUMENT) inst_edit(ui, s, dir, 0);
        else if (ui->view == PT_V_PROJECT) project_edit(ui, s, dir, 0);
        return;
    }

    /* OPTION + direction: jumps */
    if ((h & PT_K_OPTION) && dir) {
        ui->option_used = 1;
        if (ui->sel_on && ui->view == PT_V_PHRASE && (dir & (PT_K_UP | PT_K_DOWN))) {
            /* randomize notes in the selection */
            int r0, r1, c0, c1, rr;
            sel_bounds(ui, &r0, &r1, &c0, &c1);
            if (c0 == PT_PC_NOTE) {
                for (rr = r0; rr <= r1; rr++) {
                    pt_step_t *st = &s->phrase[ui->phrase_id].step[rr];
                    if (PT_NOTE_IS_PITCH(st->note)) {
                        uint32_t rn = (uint32_t)(rr * 2654435761u + ui->ms);
                        st->note = (uint8_t)clampi(st->note + ((dir & PT_K_UP) ? 1 : -1) * (int)(rn % 7), 1, 128);
                    }
                }
                pt_app_message("NOTES RANDOMIZED");
                return;
            }
        }
        option_jump(ui, s, dir);
        return;
    }

    /* SHIFT + EDIT: paste / interpolate / clone */
    if ((h & PT_K_SHIFT) && (p & PT_K_EDIT)) {
        ui->shift_used = 1; ui->edit_used = 1;
        if (grid) {
            if (ui->sel_on && ui->sel_fresh) {
                int dbl = (ui->ms - ui->last_edit_tap_ms) < DOUBLE_TAP_MS;
                if (clone_cell(ui, s, *cur_row(ui), *cur_col(ui), dbl)) ui->sel_on = 0;
                ui->last_edit_tap_ms = ui->ms;
            } else if (ui->sel_on) interpolate(ui, s);
            else paste(ui, s);
        } else if (ui->view == PT_V_INSTRUMENT && ui->clip_view == PT_V_INSTRUMENT && ui->clip_rows) {
            copy_bytes(&s->inst[ui->inst_id].param, ui->clip[0], PT_INST_PARAMS);
            s->inst[ui->inst_id].kind = ui->clip[1][0]; s->inst[ui->inst_id].preset = ui->clip[1][1];
            s->inst[ui->inst_id].used = 1;
            pt_app_message("INSTRUMENT PASTED");
        }
        return;
    }

    /* plain direction */
    if (dir && !(h & (PT_K_EDIT | PT_K_OPTION | PT_K_SHIFT))) { move_cursor(ui, s, dir); return; }

    /* OPTION tap (released without use): copy in selection mode */
    if ((r & PT_K_OPTION) && !ui->option_used) {
        if (ui->sel_on) sel_copy(ui, s, 0);
        else if (ui->view == PT_V_INSTRUMENT && s->inst[ui->inst_id].used && kind_has_page(s->inst[ui->inst_id].kind)) {
            ui->inst_list = !ui->inst_list;     /* SYNTH, DRUM, BASS: B flips between the page and the list */
            ui->drum_pad = -1;
            panel_cursor_fix(ui, s);
        }
    }
    /* EDIT tap / double tap */
    if ((r & PT_K_EDIT) && !ui->edit_used) {
        int dbl = (ui->ms - ui->last_edit_tap_ms) < DOUBLE_TAP_MS;
        ui->last_edit_tap_ms = dbl ? 0 : ui->ms;
        if (grid) {
            cell_t c;
            int row = *cur_row(ui), col = *cur_col(ui);
            if (!cell_at(ui, s, row, col, &c)) return;
            if (dbl) { if (!new_unused(ui, s, row, col)) { /* no new item on this column */ } }
            else if (cell_empty(&c)) { cell_insert_default(ui, &c); remember(ui, &c); }
            else if (c.kind == CK_BIT) cell_clear(ui, &c);
        } else if (ui->view == PT_V_PROJECT) project_action(ui, s, dbl);
    }
}

/* -------------------------------------------------------- key plumbing */

void pt_app_keys(uint32_t held, uint32_t ms)
{
    pt_ui_t *ui = &g_ui;
    ui->ms = ms;
    ui->prev_held = ui->held;
    ui->held = held;
    ui->pressed = held & ~ui->prev_held;
    ui->released = ui->prev_held & ~held;
    if (ui->pressed & PT_K_EDIT) { ui->edit_used = 0; ui->edit_down_ms = ms; }
    if (ui->pressed & PT_K_OPTION) ui->option_used = 0;
    if (ui->pressed & PT_K_SHIFT) ui->shift_used = 0;
    if (ui->pressed & PT_K_PLAY) ui->play_used = 0;
    /* a modifier pressed while EDIT/OPTION is down means they were used as modifiers */
    if ((ui->pressed & (PT_K_EDIT | PT_K_OPTION | PT_K_SHIFT | PT_K_PLAY)) && (ui->held & PT_K_EDIT) && !(ui->pressed & PT_K_EDIT)) ui->edit_used = 1;
    if ((ui->pressed & (PT_K_EDIT | PT_K_OPTION | PT_K_SHIFT | PT_K_PLAY | PT_K_DIRS)) && (ui->held & PT_K_OPTION) && !(ui->pressed & PT_K_OPTION)) ui->option_used = 1;
    panel_cursor_fix(ui, &g_song);
    if (ui->view == PT_V_SCENE) {
        /* a scene counts as made (so PERFORM's Select + UP / DOWN stops on it and the SCENE view
         * names it) the moment it gets content, whichever way: A, A + direction, A + B, paste,
         * interpolate, a selection nudge. Compare the scenes before and after the key, 512 bytes. */
        static pt_scene_t before[PT_SCENES];
        int i;
        for (i = 0; i < PT_SCENES; i++) before[i] = g_song.scene[i];
        handle_input(ui, &g_song);
        for (i = 0; i < PT_SCENES; i++) {
            const pt_scene_t *a = &g_song.scene[i], *b = &before[i];
            int k, same = a->song_row == b->song_row && a->mute_mask == b->mute_mask && a->fx_latch == b->fx_latch;
            for (k = 0; same && k < PT_NAME_LEN; k++) same = a->name[k] == b->name[k];
            if (!same) g_song.scene[i].used = 1;
        }
    } else handle_input(ui, &g_song);
    panel_cursor_fix(ui, &g_song);
    if (ui->released & PT_K_SHIFT) ui->sel_fresh = 0;
    ui->song_row = clampi(ui->song_row, 0, PT_SONG_ROWS - 1);
    if (ui->song_row < ui->song_scroll) ui->song_scroll = ui->song_row;
    if (ui->song_row >= ui->song_scroll + 16) ui->song_scroll = ui->song_row - 15;
    if (ui->scene_id < ui->scene_scroll) ui->scene_scroll = ui->scene_id;
    if (ui->scene_id >= ui->scene_scroll + 16) ui->scene_scroll = ui->scene_id - 15;
}

static uint32_t buttons_to_keys(const pt_buttons_t *b, const pt_keyboard_t *k)
{
    uint32_t h = b->held, keys = 0;
    if (h & PT_BTN_UP) keys |= PT_K_UP;
    if (h & PT_BTN_DOWN) keys |= PT_K_DOWN;
    if (h & PT_BTN_LEFT) keys |= PT_K_LEFT;
    if (h & PT_BTN_RIGHT) keys |= PT_K_RIGHT;
    if (h & PT_BTN_A) keys |= PT_K_EDIT;
    if (h & PT_BTN_B) keys |= PT_K_OPTION;
    if (h & (PT_BTN_L1 | PT_BTN_X)) keys |= PT_K_SHIFT;
    if (h & PT_BTN_START) keys |= PT_K_PLAY;
    if (h & PT_BTN_R1) keys |= PT_K_GROUP;
    if (h & PT_BTN_Y) keys |= PT_K_THROW;
    if (h & PT_BTN_SELECT) keys |= PT_K_SELECT;
    if (k && k->docked) {
        /* USB keyboard: arrows, X = EDIT, Z = OPTION, Shift = SHIFT, Space = PLAY,
         * Tab = Select, C = R1 (groups), V = Y (throws) */
#define KD(u) ((k->keys[(u) >> 5] >> ((u) & 31)) & 1u)
        if (KD(0x52)) keys |= PT_K_UP;
        if (KD(0x51)) keys |= PT_K_DOWN;
        if (KD(0x50)) keys |= PT_K_LEFT;
        if (KD(0x4F)) keys |= PT_K_RIGHT;
        if (KD(0x1B)) keys |= PT_K_EDIT;
        if (KD(0x1D)) keys |= PT_K_OPTION;
        if (KD(0xE1) || KD(0xE5)) keys |= PT_K_SHIFT;
        if (KD(0x2C)) keys |= PT_K_PLAY;
        if (KD(0x2B)) keys |= PT_K_SELECT;
        if (KD(0x06)) keys |= PT_K_GROUP;
        if (KD(0x19)) keys |= PT_K_THROW;
#undef KD
    }
    return keys;
}

/* --------------------------------------------------------- entry points */

void pt_app_init(void)
{
    pt_ui_t *ui = &g_ui;
    int i;
    uint8_t *b = (uint8_t *)ui;
    for (i = 0; i < (int)sizeof *ui; i++) b[i] = 0;
    pt_snd_init();
    pt_song_demo(&g_song);
#ifdef PT_HOST
    /* PT_SONG=mixcheck: boot on MIX CHECK instead of POCKET HOUSE (the mix toolkit's renders) */
    if (getenv("PT_SONG") && strcmp(getenv("PT_SONG"), "mixcheck") == 0) { pt_song_mixcheck(&g_song); ui->demo_pick = 1; }
#endif
    if (pt_song_load_slot(&g_song, 0) == 0) pt_app_message("LOADED SLOT 0");
    inst_params_to_snd(&g_song);
    mixer_to_snd(&g_song);
    master_to_snd(&g_song);
    pt_seq_init(&g_seq, &g_song);
    pt_seq_set_global(&g_seq);
    pt_snd_set_tempo((float)g_seq.bpm);
    ui->view = PT_V_SONG;
    ui->hold_mute_track = -1; ui->hold_solo_track = -1;
    ui->drum_pad = -1;
    ui->bass_item = PT_BASS_SWITCHES;   /* CUTOFF */
    ui->last_chain = 1; ui->last_phrase = 1; ui->last_inst = 0;
    ui->last_note = PT_NOTE_FROM_MIDI(60); ui->last_vel = PT_VEL_DEFAULT;
    ui->last_fx = PT_FX_ARP; ui->last_fxv = 0;
    ui->last_tbl_tsp = 0x80; ui->last_tbl_vol = 0xFE; ui->last_groove = 6;
    ui->chain_id = 1; ui->phrase_id = 1; ui->table_id = 0;
    ui->dirty = 1;
#ifdef PT_HOST
    /* PT_SOLO=1,3: solo these tracks (0 based) for stem renders and level measurements on the Mac */
    if (getenv("PT_SOLO")) {
        const char *p = getenv("PT_SOLO");
        while (*p) {
            if (*p >= '0' && *p <= '7') pt_seq_set_solo(&g_seq, *p - '0', 1);
            p++;
        }
    }
#endif
}

/* the Pocket HAL clears its readout's MAX and DROPS here; the host and the tests have none */
__attribute__((weak)) void pt_hal_diag_reset(void) { }

void pt_app_tick(const pt_buttons_t *b, const pt_keyboard_t *k, uint32_t ms)
{
    pt_ui_t *ui = &g_ui;
    uint8_t eff;
    int i, blink;
    pt_app_keys(buttons_to_keys(b, k), ms);

    /* throws: Y + button while held, plus whatever the scene latched */
    ui->throws = 0;
    if (ui->held & PT_K_THROW) {
        if (ui->held & PT_K_EDIT) ui->throws |= 1u << PT_FX_FILTER_SWEEP;
        if (ui->held & PT_K_OPTION) ui->throws |= 1u << PT_FX_TAPE_STOP;
        if (ui->held & PT_K_SHIFT) ui->throws |= 1u << PT_FX_STUTTER;
        if (ui->held & PT_K_UP) ui->throws |= 1u << PT_FX_REVERB_WASH;
        if (ui->held & PT_K_DOWN) ui->throws |= 1u << PT_FX_DELAY_THROW;
        if (ui->held & PT_K_LEFT) ui->throws |= 1u << PT_FX_LOW_CUT;
        if (ui->held & PT_K_RIGHT) ui->throws |= 1u << PT_FX_HIGH_CUT;
    }
    eff = (uint8_t)(ui->throws | g_seq.fx_latch);
    if (eff != ui->throws_sent) {
        for (i = 0; i < PT_FX_THROW_COUNT; i++) {
            int was = (ui->throws_sent >> i) & 1, now = (eff >> i) & 1;
            if (was != now) pt_snd_fx_throw(i, now);
        }
        ui->throws_sent = eff;
        ui->dirty = 1;
    }
    g_seq.fx_latch_dirty = 0;
    {
        static uint16_t last_bpm = 0;
        if (g_seq.bpm != last_bpm) { last_bpm = g_seq.bpm; pt_snd_set_tempo((float)last_bpm); ui->dirty = 1; }
    }
    {
        /* the PROJECT readout's MAX and DROPS count from each Start, so a test reads one play;
         * a stop (the song's own HOP FF included) redraws once, so the page shows the final count */
        static int was_playing = 0;
        if (g_seq.playing && !was_playing) pt_hal_diag_reset();
        if (!g_seq.playing && was_playing) ui->dirty = 1;
        was_playing = g_seq.playing;
    }
    blink = (ms / 250) & 1;
    /* the pixel art pages show no cue blink: no full redraw for them */
    if (blink != ui->blink) { ui->blink = blink; if (pt_page(ui, &g_song) == PT_PAGE_NONE) ui->dirty = 1; }
    if (ui->msg[0] && ms >= ui->msg_until) { ui->msg[0] = 0; ui->dirty = 1; }
}

/* stereo pairs written but not yet heard (the Pocket HAL); the host and the tests report 0 */
uint32_t pt_hal_audio_queued(void);

/* Screen timing for the PROJECT readout: the slowest draw and the longest gap between frames,
 * for SONG and for the MIXER, since the MIXER felt sluggish while the audio stayed fine. */
static uint32_t s_ui_draw[2], s_ui_gap[2], s_ui_last_us;
const char *pt_app_ui_stats(void)
{
    static char line[64];
    char *o = line;
    static const char *nm[2] = { "SONG", "MIX" };
    for (int i = 0; i < 2; i++) {
        uint32_t d = s_ui_draw[i], g = s_ui_gap[i] / 1000u, v;
        char num[8]; int n;
        const char *a = nm[i]; while (*a) *o++ = *a++;
        *o++ = ' '; *o++ = 'D';
        n = 0; v = d; do { num[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 7); while (n) *o++ = num[--n];
        *o++ = 'U'; *o++ = 'S'; *o++ = ' '; *o++ = 'G';
        n = 0; v = g; do { num[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 7); while (n) *o++ = num[--n];
        *o++ = 'M'; *o++ = 'S'; *o++ = ' '; *o++ = ' ';
    }
    *o = 0;
    return line;
}

static void pt_app_draw_inner(uint8_t *fb, uint16_t *palette_rgb565);

/* Whether the last pt_app_draw touched the framebuffer: the Pocket's main loop skips the copy out
 * and the flip on a frame that changed nothing (a 76.8 KB memcpy 60 times a second otherwise) */
static int s_drawn = 1;
int pt_app_drawn(void) { return s_drawn; }

void pt_app_draw(uint8_t *fb, uint16_t *palette_rgb565)
{
    int page = pt_page(&g_ui, &g_song), k = page == PT_PAGE_MIXER ? 1 : g_ui.view == PT_V_SONG ? 0 : -1;
    uint32_t t0 = pt_hal_us();
    if (k >= 0 && s_ui_last_us && g_seq.playing) { uint32_t gap = t0 - s_ui_last_us; if (gap > s_ui_gap[k]) s_ui_gap[k] = gap; }
    s_ui_last_us = t0;
    s_drawn = 0;
    pt_app_draw_inner(fb, palette_rgb565);
    if (k >= 0 && g_seq.playing) { uint32_t d = pt_hal_us() - t0; if (d > s_ui_draw[k]) s_ui_draw[k] = d; }
}

static void pt_app_draw_inner(uint8_t *fb, uint16_t *palette_rgb565)
{
    pt_ui_t *ui = &g_ui;
    /* draw the tick being heard, not the one just rendered (pt_seq_view) */
    static pt_seq_t view;
    pt_seq_view(&g_seq, pt_hal_audio_queued(), &view);
    static uint32_t last_tick = 0xFFFFFFFFu;
    static uint8_t panel_params[PT_INST_PARAMS];
    int page = pt_page(ui, &g_song);
    if (page == PT_PAGE_MIXER || page == PT_PAGE_DRUMS || page == PT_PAGE_BASS) {
        /* meters, faders, mute LEDs and the status line move on their own: a frame redraws only
         * what changed (pt_screens_live), the whole page only after a key or a message */
        /* A full page costs ~15 ms on the Pocket (measured); on the MIXER the live pass already
         * redraws faders, meters, LEDs and the message, so only opening the page or moving to
         * another strip needs the whole thing. */
        static int full_page = -1, full_track = -1;
        int need_full = ui->dirty && (page != PT_PAGE_MIXER || page != full_page || ui->track != full_track);
        if (page != full_page) need_full = 1;
        if (need_full) {
            ui->dirty = 0; full_page = page; full_track = ui->track;
            pt_screens_draw(fb, palette_rgb565, ui, &g_song, &view);
        } else { ui->dirty = 0; pt_screens_live(fb, ui, &g_song, &view); }
        s_drawn = 1;
        return;
    }
    /* While playing, redraw when a play head moves to another step, not on every tick: a grid
     * screen costs ~4 ms on the Pocket and ticks come 50 times a second at 128 BPM. A table's
     * row counts only on the TABLE view, the one screen that shows it: every instrument runs its
     * table at TIC 1, so the row moves on every tick, and in the key it made SONG and PROJECT
     * redraw on 51 frames a second (about 20% of the Pocket's CPU, 2026-10-21). */
    uint32_t key = 0;
    if (view.playing) {
        int t, tbl = ui->view == PT_V_TABLE;
        for (t = 0; t < PT_TRACKS; t++)
            key = key * 31u + ((uint32_t)view.t[t].active | (uint32_t)view.t[t].row << 1 | (uint32_t)view.t[t].step << 6 |
                               (uint32_t)view.t[t].song_row << 11 | (tbl ? (uint32_t)view.t[t].tbl.row << 19 : 0u));
        key ^= pt_seq_bar(&view) << 3;
    }
    if (!ui->dirty && !(view.playing && key != last_tick)) return;
    last_tick = key;
    if (pt_inst_panel(ui, &g_song)) {
        /* the knob panel shows nothing of the play head: on a sequencer tick it only redraws when
         * a P command turned one of its knobs, so the audio loop keeps that time */
        const uint8_t *pp = g_song.inst[ui->inst_id].param;
        int i, same = 1;
        for (i = 0; i < PT_INST_PARAMS; i++) if (panel_params[i] != pp[i]) { same = 0; panel_params[i] = pp[i]; }
        if (same && !ui->dirty) return;
    }
    ui->dirty = 0;
    s_drawn = 1;
    pt_screens_draw(fb, palette_rgb565, ui, &g_song, &view);
}

void pt_app_render(int16_t *lr, int frames)
{
    int off = 0;
    while (frames > 0) {
        int n = pt_seq_slice(&g_seq, frames);
        pt_snd_render(lr + off * 2, n);
        off += n;
        frames -= n;
    }
}
