#include <string.h>
/* seq.c: sample accurate sequencer, M8 model. See seq.h. */
#include "seq.h"
#include "pt_hal_compat.h"

static pt_seq_t *g_seq = 0;

/* ------------------------------------------------------------ small math */

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static uint32_t rnd(pt_seq_t *s)
{
    s->rng = s->rng * 1664525u + 1013904223u;
    return s->rng >> 8;
}

/* 32 entry sine, amplitude 127 */
static const int8_t sine32[32] = {
    0, 25, 49, 71, 90, 106, 117, 125, 127, 125, 117, 106, 90, 71, 49, 25,
    0, -25, -49, -71, -90, -106, -117, -125, -127, -125, -117, -106, -90, -71, -49, -25};

static void recalc(pt_seq_t *s)
{
    /* samples per tick = 48000 * 60 / (bpm * 24) = 120000 / bpm, in 16.16 */
    uint64_t num = ((uint64_t)PT_RATE * 60u / PT_TICKS_PER_BEAT) << 16;
    uint32_t den = s->bpm ? s->bpm : 120;
    s->tick_len_fp = (uint32_t)(num / den);
}

uint32_t pt_seq_samples_per_tick(const pt_seq_t *s) { return s->tick_len_fp >> 16; }

static void schedule_next_tick(pt_seq_t *s)
{
    s->acc_fp += s->tick_len_fp;
    s->samples_to_tick = s->acc_fp >> 16;
    s->acc_fp &= 0xFFFFu;
}

/* ------------------------------------------------------------- voices */

static int inst_kind(const pt_seq_t *s, int track, int inst)
{
    if (inst >= 0 && inst < PT_INSTRUMENTS) return s->song->inst[inst].kind;
    return s->song->track_kind[track];
}

int pt_seq_any_solo(const pt_seq_t *s)
{
    int t;
    for (t = 0; t < PT_TRACKS; t++) if (s->t[t].solo) return 1;
    return 0;
}

int pt_seq_track_muted(const pt_seq_t *s, int track)
{
    const pt_seq_track_t *tr = &s->t[track];
    int inst = tr->inst == PT_NONE ? -1 : tr->inst;
    if (tr->mute) return 1;
    if (pt_seq_any_solo(s) && !tr->solo) return 1;
    if (s->scene_mute & (1u << track)) return 1;
    if (s->group_mute & (1u << inst_kind(s, track, inst))) return 1;
    return 0;
}

static void voice_off(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    if (tr->note != PT_NONE) {
        pt_snd_note_off(track);
        tr->note = PT_NONE;
    }
}

/* Push the summed pitch and volume to the engine when they changed. */
static void send_mods(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    int inst = tr->inst == PT_NONE ? -1 : tr->inst;
    int kind = inst_kind(s, track, inst);
    int pitch = tr->pitch_fx + tr->arp_off + tr->vib_off + tr->porta_cur + tr->tbl_tsp * 256;
    /* the instrument's VOLUME is its level, 64 = unity (2026-10-21; before it was only the velocity
     * a step without one took, so the INSTRUMENT list's VOLUME did nothing to a played note) */
    int level = inst >= 0 ? s->song->inst[inst].volume : 0x64;
    int vol = (((int)tr->vel * (tr->tbl_vol + 1)) / 256) * level / 0x64 + tr->vol_off;
    pitch = clampi(pitch, -48 * 256, 48 * 256);
    vol = clampi(vol, 0, 127);
    if (tr->note == PT_NONE) return;
    /* the performance params carry the track in the inst argument */
    if (pitch != tr->pitch_sent) {
        tr->pitch_sent = (int16_t)pitch;
        pt_snd_param(kind, track, PT_PARAM_PITCH, pitch);
    }
    if (vol != tr->vol_sent) {
        tr->vol_sent = (int16_t)vol;
        pt_snd_param(kind, track, PT_PARAM_VOLUME, vol);
    }
}

static void table_start(pt_seq_t *s, int track, pt_tbl_run_t *tb, int id, int tic)
{
    (void)s; (void)track;
    tb->id = (uint8_t)id;
    tb->row = 0;
    tb->tic = (uint8_t)tic;
    tb->ctr = 0;
    tb->on = 1;
    tb->hop_left = 0;
    tb->started = 0;
    tb->wait = 0;
}

/* Note on. `retrig` 1: a fresh trigger (instrument column present): the
 * relative offsets reset and the table restarts. 0: legato note change. */
static void trigger(pt_seq_t *s, int track, int midi, int vel, int retrig)
{
    pt_seq_track_t *tr = &s->t[track];
    const pt_instrument_t *in;
    int inst = tr->inst == PT_NONE ? 0 : tr->inst;
    in = &s->song->inst[inst];
    midi = clampi(midi, 0, 127);
    vel = clampi(vel, 0, 127);
    tr->vel = (uint8_t)vel;
    if (retrig) {
        tr->vol_off = 0;
        tr->pitch_fx = 0;
        tr->porta_cur = 0;
        tr->porta_target = 0;
        tr->porta_ticks = 0;
        tr->tbl_tsp = 0;
        tr->tbl_vol = 0xFF;
        table_start(s, track, &tr->tbl, in->table, in->table_tic);
        if (tr->aux.on) { tr->aux.row = 0; tr->aux.ctr = 0; }
        if (tr->note != PT_NONE) pt_snd_note_off(track);
    } else if (tr->tbl.on && tr->tbl.tic == 0) {
        /* TIC00: the table steps once per trigger */
        tr->tbl.row = (uint8_t)((tr->tbl.row + 1) & 15);
    }
    tr->pitch_sent = 0;
    tr->vol_sent = vel;
    if (pt_seq_track_muted(s, track)) { tr->note = PT_NONE; return; }
    if (vel == 0) { voice_off(s, track); return; }
    /* drums are one shots: their level rides the hit (the others take VOLUME through send_mods) */
    pt_snd_note_on(in->kind, inst, midi, in->kind == PT_KIND_DRUM ? clampi(vel * in->volume / 0x64, 1, 127) : vel, track);
    tr->note = (uint8_t)midi;
    send_mods(s, track);
}

/* ---------------------------------------------------------- positions */

static int groove_ticks(pt_seq_t *s, pt_seq_track_t *tr)
{
    const pt_groove_t *g = &s->song->groove_list[tr->groove < PT_GROOVES ? tr->groove : 0];
    int tries = PT_GROOVE_LEN + 1;
    while (tries-- > 0) {
        uint8_t v;
        if (tr->gpos >= PT_GROOVE_LEN) tr->gpos = 0;
        v = g->ticks[tr->gpos];
        if (v == PT_NONE) {
            if (tr->gpos == 0) return PT_TICKS_PER_STEP; /* empty groove */
            tr->gpos = 0;
            continue;
        }
        tr->gpos++;
        return v;
    }
    return PT_TICKS_PER_STEP;
}

static void clear_step_fx(pt_seq_track_t *tr)
{
    tr->delay = 0; tr->kill = 0; tr->off = 0;
    tr->ret_ticks = 0; tr->ret_single = 0;
    tr->arp_on = 0; tr->arp_off = 0;
    tr->pbn = 0;
    tr->vib_on = 0; tr->vib_off = 0;
}

static void track_reset_runtime(pt_seq_track_t *tr)
{
    clear_step_fx(tr);
    tr->rep_on = 0; tr->rto_on = 0;
    tr->hop_pending = 0; tr->stop_pending = 0; tr->sng_on = 0;
    tr->tbl.on = 0; tr->aux.on = 0;
    tr->porta_ticks = 0; tr->porta_cur = 0;
    tr->vol_off = 0; tr->pitch_fx = 0; tr->tbl_tsp = 0; tr->tbl_vol = 0xFF;
    tr->gpos = 0; tr->row_tick = 0; tr->loop_count = 0;
}

static void track_stop(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    voice_off(s, track);
    tr->active = 0;
    tr->phrase = PT_NONE;
    tr->ticks_left = 0;
}

/* Enter chain step `step`; 0 if that step is empty. */
static int load_step(pt_seq_t *s, int track, int step)
{
    pt_seq_track_t *tr = &s->t[track];
    const pt_chain_t *ch;
    if (tr->chain == PT_NONE || tr->chain >= PT_CHAINS) return 0;
    ch = &s->song->chain[tr->chain];
    if (step < 0 || step >= PT_CHAIN_LEN) return 0;
    if (ch->phrase[step] == PT_NONE || ch->phrase[step] >= PT_PHRASES) return 0;
    tr->step = (uint8_t)step;
    tr->phrase = ch->phrase[step];
    tr->transpose = ch->transpose[step];
    tr->row = 0;
    tr->active = 1;
    tr->ticks_left = 0;
    return 1;
}

static int load_chain(pt_seq_t *s, int track, int chain)
{
    pt_seq_track_t *tr = &s->t[track];
    tr->chain = (uint8_t)chain;
    tr->step = 0;
    tr->hop_pending = 0;
    if (chain == PT_NONE || !load_step(s, track, 0)) {
        tr->active = 0;
        tr->phrase = PT_NONE;
        return 0;
    }
    return 1;
}

static int load_song_row(pt_seq_t *s, int track, int row)
{
    pt_seq_track_t *tr = &s->t[track];
    row = clampi(row, 0, PT_SONG_ROWS - 1);
    tr->song_row = (uint8_t)row;
    tr->loop_mode = PT_LOOP_SONG;
    return load_chain(s, track, s->song->song[row][track]);
}

static void apply_scene_now(pt_seq_t *s, int scene)
{
    const pt_scene_t *sc;
    if (scene < 0 || scene >= PT_SCENES) return;
    sc = &s->song->scene[scene];
    s->scene_mute = sc->mute_mask;
    if (s->fx_latch != sc->fx_latch) { s->fx_latch = sc->fx_latch; s->fx_latch_dirty = 1; }
}

/* A cue lands on this track. */
static void land_cue(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    int row = tr->cue_row;
    tr->cue_row = -1;
    if (row < 0) return;
    voice_off(s, track);
    track_reset_runtime(tr);
    if (!load_song_row(s, track, row)) track_stop(s, track);
    if (s->cue_scene >= 0) { apply_scene_now(s, s->cue_scene); s->cue_scene = -1; }
    if (s->cue_row_all == row) {
        int t, any = 0;
        for (t = 0; t < PT_TRACKS; t++) if (s->t[t].cue_row == row) any = 1;
        if (!any) s->cue_row_all = -1;
    }
}

/* The chain on this track finished (or HOP/SNG moved it). */
static void chain_finished(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    if (tr->cue_row >= 0 && tr->cue_quant == PT_QUANT_CHAIN_END) { land_cue(s, track); return; }
    if (tr->loop_mode == PT_LOOP_CHAIN) { if (!load_step(s, track, 0)) track_stop(s, track); return; }
    if (tr->loop_mode == PT_LOOP_PHRASE) { tr->row = 0; tr->active = 1; return; }
    {
        int next = tr->song_row + 1;
        if (next >= PT_SONG_ROWS || s->song->song[next][track] == PT_NONE)
            next = pt_song_block_start(s->song, track, tr->song_row);
        if (s->song->song[next][track] == PT_NONE) { track_stop(s, track); tr->song_row = (uint8_t)next; return; }
        if (!load_song_row(s, track, next)) track_stop(s, track);
    }
}

/* Move to the next phrase row after a step ran out of ticks. */
static void track_next_row(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    if (!tr->active) return;
    if (tr->stop_pending) { tr->stop_pending = 0; track_stop(s, track); return; }
    if (tr->sng_on) {
        int next = clampi(tr->song_row + tr->sng_pending, 0, PT_SONG_ROWS - 1);
        tr->sng_on = 0;
        if (s->song->song[next][track] != PT_NONE) {
            voice_off(s, track);
            if (!load_song_row(s, track, next)) track_stop(s, track);
            return;
        }
    }
    if (tr->hop_pending) {
        int row = tr->hop_row;
        tr->hop_pending = 0;
        if (tr->loop_mode == PT_LOOP_PHRASE) { tr->row = (uint8_t)row; return; }
        if (!load_step(s, track, tr->step + 1)) { chain_finished(s, track); }
        if (tr->active) tr->row = (uint8_t)(row & 15);
        return;
    }
    tr->row++;
    if (tr->row >= PT_STEPS) {
        tr->row = 0;
        tr->loop_count++;
        if (tr->loop_mode == PT_LOOP_PHRASE) return;
        if (!load_step(s, track, tr->step + 1)) chain_finished(s, track);
    }
}

/* ------------------------------------------------------------- fx core */

static void exec_fx(pt_seq_t *s, int track, uint8_t fx, uint8_t v, int in_table, pt_tbl_run_t *tb);

/* REP/RTO/RND operate on the last executed command of the track. */
static void remember_fx(pt_seq_track_t *tr, uint8_t fx, uint8_t v, int col)
{
    if (fx == PT_FX_REP || fx == PT_FX_RTO || fx == PT_FX_RND || fx == PT_FX_NONE) return;
    tr->rep_fx = fx; tr->rep_val = v; tr->rep_col = (uint8_t)col;
}

static void exec_fx(pt_seq_t *s, int track, uint8_t fx, uint8_t v, int in_table, pt_tbl_run_t *tb)
{
    pt_seq_track_t *tr = &s->t[track];
    int inst = tr->inst == PT_NONE ? -1 : tr->inst;
    int kind = inst_kind(s, track, inst);
    switch (fx) {
    case PT_FX_NONE: break;
    case PT_FX_ARP:
        tr->arp_on = 1; tr->arp_x = v >> 4; tr->arp_y = v & 15;
        tr->arp_idx = 0; tr->arp_ctr = 0;
        if (tr->arp_speed == 0) tr->arp_speed = 1;
        break;
    case PT_FX_ARC: tr->arp_mode = v >> 4; tr->arp_speed = (uint8_t)((v & 15) ? (v & 15) : 1); break;
    case PT_FX_CHA: break; /* handled by the step reader */
    case PT_FX_DEL:
        if (in_table && tb) tb->wait = v;   /* table head waits v ticks */
        break;                /* in a phrase DEL is handled before the step runs */
    case PT_FX_GRV: if (v < PT_GROOVES) { tr->groove = v; tr->gpos = 0; } break;
    case PT_FX_GGR: if (v < PT_GROOVES) { int t; for (t = 0; t < PT_TRACKS; t++) { s->t[t].groove = v; s->t[t].gpos = 0; } s->song->groove = v; } break;
    case PT_FX_HOP:
        if (in_table && tb) {
            if (tb->hop_left == 0 && (v >> 4) != 0) tb->hop_left = (uint8_t)((v >> 4) + 1);
            if ((v >> 4) == 0 || tb->hop_left > 1) { if (tb->hop_left) tb->hop_left--; tb->row = (uint8_t)(v & 15); tb->hop_row = 1; }
            else tb->hop_left = 0;
        } else if (v == 0xFF) tr->stop_pending = 1;
        else { tr->hop_pending = 1; tr->hop_row = (uint8_t)(v & 15); }
        break;
    case PT_FX_INS: if (v < PT_INSTRUMENTS) tr->inst = v; break;
    case PT_FX_KIL: tr->kill = v ? v : 1; if (v == 0) voice_off(s, track); break;
    case PT_FX_OFF: tr->off = v ? v : 1; if (v == 0) voice_off(s, track); break;
    case PT_FX_RET:
        if ((v & 15) == 0) { tr->ret_single = (uint8_t)((v >> 4) ? (v >> 4) : 1); tr->ret_ticks = 0; }
        else { tr->ret_ticks = v & 15; tr->ret_vol = v >> 4; tr->ret_single = 0; }
        break;
    case PT_FX_REP:
        if (v == 0) tr->rep_on = 0;
        else { tr->rep_on = 1; tr->rep_inc = (int8_t)v; tr->rep_armed = 1; }
        break;
    case PT_FX_RTO: tr->rto_on = 1; tr->rto = v; break;
    case PT_FX_RND:
        if (tr->rep_fx) {
            int lo = (int)(tr->rep_val & 15), hi = (int)(tr->rep_val >> 4);
            int rl = (int)(v & 15), rh = (int)(v >> 4);
            if (rh) hi = clampi(hi + (int)(rnd(s) % (2 * rh + 1)) - rh, 0, 15);
            if (rl) lo = clampi(lo + (int)(rnd(s) % (2 * rl + 1)) - rl, 0, 15);
            exec_fx(s, track, tr->rep_fx, (uint8_t)((hi << 4) | lo), in_table, tb);
        }
        break;
    case PT_FX_PSL: tr->porta_ticks = v; break;
    case PT_FX_PBN: tr->pbn = (int16_t)((int8_t)v * 8); break;
    case PT_FX_PVB: tr->vib_on = 1; tr->vib_speed = (uint8_t)((v >> 4) + 1); tr->vib_depth = (uint8_t)(v & 15); break;
    case PT_FX_PVX: tr->vib_on = 1; tr->vib_speed = (uint8_t)(((v >> 4) + 1) * 2); tr->vib_depth = (uint8_t)((v & 15) * 4); break;
    case PT_FX_SNG: tr->sng_on = 1; tr->sng_pending = (int8_t)v; break;
    case PT_FX_NTH: break; /* handled by the step reader */
    case PT_FX_TBL: table_start(s, track, &tr->tbl, v, tr->tbl.tic ? tr->tbl.tic : 1); if (inst >= 0) s->song->inst[inst].table = v; break;
    case PT_FX_THO: if (tb) { tb->row = (uint8_t)(v & 15); tb->hop_row = 1; } else { tr->tbl.row = (uint8_t)(v & 15); tr->tbl.hop_row = 1; } break;
    case PT_FX_TIC: if (in_table && tb) tb->tic = v; else { tr->tbl.tic = v; if (inst >= 0) s->song->inst[inst].table_tic = v; } break;
    case PT_FX_TBX: if (v == 0) tr->aux.on = 0; else table_start(s, track, &tr->aux, v, 1); break;
    case PT_FX_TPO: if (v) { s->bpm = (uint16_t)clampi(v, PT_BPM_MIN, PT_BPM_MAX); s->song->bpm = s->bpm; recalc(s); } break;
    case PT_FX_TSP: s->song->transpose = (int8_t)v; break;
    case PT_FX_VOL: tr->vol_off = (int8_t)clampi(tr->vol_off + (int8_t)v, -127, 127); break;
    case PT_FX_PIT: tr->pitch_fx = (int16_t)clampi(tr->pitch_fx + (int8_t)v * 256, -48 * 256, 48 * 256); break;
    case PT_FX_FIN: tr->pitch_fx = (int16_t)clampi(tr->pitch_fx + (int8_t)v * 2, -48 * 256, 48 * 256); break;
    case PT_FX_VT1: case PT_FX_VT2: case PT_FX_VT3: case PT_FX_VT4:
    case PT_FX_VT5: case PT_FX_VT6: case PT_FX_VT7: case PT_FX_VT8: {
        int tt = fx - PT_FX_VT1;
        s->song->track_vol[tt] = v;     /* the MIXER fader follows, and it saves */
        pt_snd_param(inst_kind(s, tt, s->t[tt].inst == PT_NONE ? -1 : s->t[tt].inst), tt, PT_PARAM_TRACK_VOL, v);
        break;
    }
    default:
        if (fx >= PT_FX_PARAM0 && fx <= PT_FX_PARAM15) {
            int i = inst < 0 ? 0 : inst;
            s->song->inst[i].param[fx - PT_FX_PARAM0] = v;
            pt_snd_param(s->song->inst[i].kind, i, fx - PT_FX_PARAM0, v);
        }
        break; /* RNL RMX SCA SCG SED NXT VMV EQM EQI: accepted, ignored */
    }
    (void)kind;
}

/* CHA / NTH gates: which side of each command column may run. */
static void step_gates(pt_seq_t *s, const pt_seq_track_t *tr, const uint8_t *fx, const uint8_t *fxv, int *left_ok, int *col_ok)
{
    int c;
    *left_ok = 1;
    for (c = 0; c < PT_FX_COLS; c++) col_ok[c] = 1;
    for (c = 0; c < PT_FX_COLS; c++) {
        int x = fxv[c] >> 4, y = fxv[c] & 15, k, lok = 1, rok = 1;
        if (fx[c] == PT_FX_CHA) {
            if (x == 0 || (x < 15 && (int)(rnd(s) % 16) >= x + 1)) lok = 0;
            if (y == 0 || (y < 15 && (int)(rnd(s) % 16) >= y + 1)) rok = 0;
        } else if (fx[c] == PT_FX_NTH) {
            if (x && ((tr->loop_count + 1) % x) != 0) lok = 0;
            if (y && ((tr->loop_count + 1) % y) != 0) rok = 0;
        } else continue;
        if (!lok) { *left_ok = 0; for (k = 0; k < c; k++) col_ok[k] = 0; }
        if (!rok) for (k = c + 1; k < PT_FX_COLS; k++) col_ok[k] = 0;
    }
}

static void exec_step(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    const pt_step_t *st;
    int c, midi = -1, retrig = 0, left_ok, col_ok[PT_FX_COLS];
    if (!tr->active || tr->phrase >= PT_PHRASES) return;
    st = &s->song->phrase[tr->phrase].step[tr->row];
    step_gates(s, tr, st->fx, st->fxv, &left_ok, col_ok);

    if (left_ok) {
        if (st->inst != PT_NONE && st->inst < PT_INSTRUMENTS) { tr->inst = st->inst; retrig = 1; }
        if (st->vel != PT_NONE) tr->vel = st->vel;
    }
    /* INS on this row takes effect for the note */
    for (c = 0; c < PT_FX_COLS; c++)
        if (col_ok[c] && st->fx[c] == PT_FX_INS && st->fxv[c] < PT_INSTRUMENTS) { tr->inst = st->fxv[c]; retrig = 1; }
    if (tr->inst == PT_NONE && PT_NOTE_IS_PITCH(st->note)) { tr->inst = 0; retrig = 1; }

    /* the note first: a trigger with an instrument resets the relative
     * offsets and restarts the table, then this row's commands apply */
    if (left_ok) {
        if (st->note == PT_NOTE_OFF) voice_off(s, track);
        else if (PT_NOTE_IS_PITCH(st->note)) {
            const pt_instrument_t *in = &s->song->inst[tr->inst == PT_NONE ? 0 : tr->inst];
            midi = PT_NOTE_TO_MIDI(st->note);
            if (in->transp) midi += tr->transpose + s->song->transpose;
            midi = clampi(midi, 0, 127);
            if (tr->porta_ticks > 0 && tr->note != PT_NONE && !retrig) {
                /* portamento: tell the engine the new note, hold the pitch
                 * where it was and glide the offset back to zero */
                int from = tr->note, diff = (midi - from) * 256;
                tr->porta_cur = (int16_t)(tr->porta_cur - diff);
                tr->porta_target = 0;
                tr->porta_step = (int16_t)(-tr->porta_cur / tr->porta_ticks);
                tr->note = (uint8_t)midi;
                if (st->vel != PT_NONE) tr->vel = st->vel;
                pt_snd_note_on(in->kind, tr->inst, midi, tr->vel, track); /* legato change */
                tr->pitch_sent = 0x7FFF; /* force a resend */
            } else {
                trigger(s, track, midi, st->vel != PT_NONE ? st->vel : (tr->vel ? tr->vel : PT_VEL_DEFAULT), retrig);
            }
        }
    }

    for (c = 0; c < PT_FX_COLS; c++) {
        if (!col_ok[c] || st->fx[c] == PT_FX_INS) continue;
        exec_fx(s, track, st->fx[c], st->fxv[c], 0, 0);
        remember_fx(tr, st->fx[c], st->fxv[c], c);
    }

    /* REP: keep repeating the last command with the increment, from the
     * row after the REP itself, until a new command sits in that column */
    if (tr->rep_on && tr->rep_fx && !tr->rep_armed) {
        uint8_t here = st->fx[tr->rep_col];
        if (here == PT_FX_NONE || here == PT_FX_REP || here == PT_FX_RTO || here == PT_FX_RND) {
            int nv = tr->rep_val + tr->rep_inc;
            if (tr->rto_on && ((tr->rep_inc > 0 && nv > tr->rto) || (tr->rep_inc < 0 && nv < tr->rto))) { nv = tr->rto; tr->rep_on = 0; }
            nv = clampi(nv, 0, 255);
            tr->rep_val = (uint8_t)nv;
            exec_fx(s, track, tr->rep_fx, (uint8_t)nv, 0, 0);
        } else tr->rep_on = 0;
    }
    tr->rep_armed = 0;
    send_mods(s, track);
}

/* One table row: N, V, then the 3 fx columns. */
static void table_row(pt_seq_t *s, int track, pt_tbl_run_t *tb)
{
    pt_seq_track_t *tr = &s->t[track];
    const pt_table_row_t *row;
    int c, left_ok, col_ok[PT_FX_COLS];
    if (!tb->on) return;
    row = &s->song->table[tb->id].row[tb->row & 15];
    step_gates(s, tr, row->fx, row->fxv, &left_ok, col_ok);
    if (left_ok) {
        if (row->transpose != PT_NONE) tr->tbl_tsp = (int8_t)((int)row->transpose - 0x80);
        if (row->vol != PT_NONE) tr->tbl_vol = row->vol;
    }
    tb->hop_row = 0;
    for (c = 0; c < PT_FX_COLS; c++) {
        if (!col_ok[c]) continue;
        exec_fx(s, track, row->fx[c], row->fxv[c], 1, tb);
        remember_fx(tr, row->fx[c], row->fxv[c], c);
    }
    if (!tb->hop_row) tb->row = (uint8_t)((tb->row + 1) & 15);
}

static void table_tick(pt_seq_t *s, int track, pt_tbl_run_t *tb)
{
    if (!tb->on || tb->tic == 0 || tb->tic >= 0xFC) {
        /* TIC00 steps on trigger; FC..FF (octave / velocity / note map, 200 Hz)
         * are not implemented: the table holds its first row */
        if (tb->on && !tb->started) { tb->started = 1; table_row(s, track, tb); }
        return;
    }
    if (tb->wait) { tb->wait--; return; }
    if (!tb->started) { tb->started = 1; tb->ctr = 0; table_row(s, track, tb); return; }
    if (++tb->ctr >= tb->tic) { tb->ctr = 0; table_row(s, track, tb); }
}

static void tick_fx(pt_seq_t *s, int track)
{
    pt_seq_track_t *tr = &s->t[track];
    int inst, kind;
    if (!tr->active) return;
    inst = tr->inst == PT_NONE ? -1 : tr->inst;
    kind = inst_kind(s, track, inst);

    if (tr->delay) {
        if (tr->row_tick > 0 && --tr->delay == 0) exec_step(s, track);
        return;
    }
    if (tr->kill && tr->row_tick > 0 && --tr->kill == 0) voice_off(s, track);
    if (tr->off && tr->row_tick > 0 && --tr->off == 0) voice_off(s, track);
    if (tr->ret_single && tr->row_tick == tr->ret_single && tr->note != PT_NONE) {
        pt_snd_note_off(track);
        pt_snd_note_on(kind, inst < 0 ? 0 : inst, tr->note, tr->vel, track);
        tr->ret_single = 0;
    }
    if (tr->ret_ticks && tr->row_tick > 0 && (tr->row_tick % tr->ret_ticks) == 0 && tr->note != PT_NONE) {
        int v = tr->vel + (tr->ret_vol < 8 ? -(8 - tr->ret_vol) * 2 : (tr->ret_vol - 8) * 2);
        tr->vel = (uint8_t)clampi(v, 1, 127);
        pt_snd_note_off(track);
        pt_snd_note_on(kind, inst < 0 ? 0 : inst, tr->note, tr->vel, track);
        tr->vol_sent = tr->vel;
    }
    if (tr->arp_on) {
        if (tr->row_tick > 0 && ++tr->arp_ctr >= tr->arp_speed) {
            tr->arp_ctr = 0;
            tr->arp_idx = (uint8_t)((tr->arp_idx + 1) % 3);
        }
        {
            int idx = tr->arp_idx;
            if (tr->arp_mode == 1) idx = 2 - idx;               /* down */
            else if (tr->arp_mode == 2) idx = (int)(rnd(s) % 3); /* random */
            tr->arp_off = (int16_t)((idx == 0 ? 0 : idx == 1 ? tr->arp_x : tr->arp_y) * 256);
        }
    }
    if (tr->pbn) tr->pitch_fx = (int16_t)clampi(tr->pitch_fx + tr->pbn, -48 * 256, 48 * 256);
    if (tr->porta_ticks && tr->porta_cur != tr->porta_target) {
        int next = tr->porta_cur + tr->porta_step;
        if ((tr->porta_step > 0 && next >= tr->porta_target) || (tr->porta_step < 0 && next <= tr->porta_target) || tr->porta_step == 0)
            next = tr->porta_target;
        tr->porta_cur = (int16_t)next;
    }
    if (tr->vib_on) {
        tr->vib_phase = (uint8_t)(tr->vib_phase + tr->vib_speed * 6);
        tr->vib_off = (int16_t)((sine32[(tr->vib_phase >> 3) & 31] * tr->vib_depth * 24) / 127);
    }
    table_tick(s, track, &tr->tbl);
    table_tick(s, track, &tr->aux);
    send_mods(s, track);
}

static void update_mutes(pt_seq_t *s)
{
    int t;
    for (t = 0; t < PT_TRACKS; t++) {
        int m = pt_seq_track_muted(s, t);
        if (m && !s->t[t].muted_eff) voice_off(s, t);
        s->t[t].muted_eff = (uint8_t)m;
    }
}

/* ------------------------------------------------------------ the tick */

#define SEQ_HIST 64                     /* ticks of history: 64 x ~20 ms at 128 BPM, well over the audio buffer */
static struct {
    const pt_seq_t *seq;
    uint32_t pos[SEQ_HIST], tick[SEQ_HIST];
    pt_seq_track_t t[SEQ_HIST][PT_TRACKS];
    unsigned head, n;
} s_hist;

static void hist_record(const pt_seq_t *s)
{
    if (s_hist.seq != s) { s_hist.seq = s; s_hist.n = 0; }
    s_hist.head = (s_hist.head + 1) % SEQ_HIST;
    s_hist.pos[s_hist.head] = s->sample_pos;
    s_hist.tick[s_hist.head] = s->tick_count;
    memcpy(s_hist.t[s_hist.head], s->t, sizeof s->t);
    if (s_hist.n < SEQ_HIST) s_hist.n++;
}

void pt_seq_view(const pt_seq_t *live, uint32_t delay, pt_seq_t *out)
{
    unsigned i, k;
    *out = *live;
    if (s_hist.seq != live || !s_hist.n || !live->playing || !delay) return;
    uint32_t want = live->sample_pos - delay;
    for (i = 0; i < s_hist.n; i++) {
        k = (s_hist.head + SEQ_HIST - i) % SEQ_HIST;
        if ((int32_t)(want - s_hist.pos[k]) >= 0) {
            int t;
            for (t = 0; t < PT_TRACKS; t++) {
                pt_seq_track_t keep = live->t[t];
                out->t[t] = s_hist.t[k][t];
                out->t[t].cue_row = keep.cue_row;      /* cues, mutes and solos are what you just pressed */
                out->t[t].mute = keep.mute;
                out->t[t].solo = keep.solo;
            }
            out->tick_count = s_hist.tick[k];
            return;
        }
    }
}

static void do_tick(pt_seq_t *s)
{
    int t;
    int bar_start = (s->tick_count % PT_TICKS_PER_BAR) == 0;
    int any_active = 0;
    update_mutes(s);
    for (t = 0; t < PT_TRACKS; t++) any_active |= s->t[t].active;
    for (t = 0; t < PT_TRACKS; t++) {
        pt_seq_track_t *tr = &s->t[t];
        /* cues that wait for the bar or for the next step */
        if (tr->cue_row >= 0) {
            if (tr->cue_quant == PT_QUANT_BAR && bar_start) land_cue(s, t);
            else if (tr->cue_quant == PT_QUANT_NOW && tr->ticks_left == 0) land_cue(s, t);
            /* a stopped track has no chain end of its own: it joins on the next bar, so it starts on
             * the downbeat with the tracks that are playing (going at once started it mid bar, out
             * of step with the drums for good); with nothing playing it goes now */
            else if (!tr->active && tr->cue_quant == PT_QUANT_CHAIN_END && (bar_start || !any_active)) land_cue(s, t);
        }
        if (!tr->active) continue;
        if (tr->ticks_left == 0) {
            int tries = PT_STEPS + 1;
            int ticks = groove_ticks(s, tr);
            while (ticks == 0 && tries-- > 0) {      /* 00 skips the step */
                track_next_row(s, t);
                if (!tr->active) break;
                ticks = groove_ticks(s, tr);
            }
            if (!tr->active) continue;
            tr->ticks_left = (uint8_t)(ticks ? ticks : PT_TICKS_PER_STEP);
            tr->row_tick = 0;
            clear_step_fx(tr);
            {
                /* DEL: the whole row runs later */
                const pt_step_t *st = &s->song->phrase[tr->phrase].step[tr->row];
                int c, d = 0;
                for (c = 0; c < PT_FX_COLS; c++) if (st->fx[c] == PT_FX_DEL) d = st->fxv[c];
                if (d > 0) tr->delay = (uint8_t)d; else exec_step(s, t);
            }
        }
        tick_fx(s, t);
        tr->row_tick++;
        if (--tr->ticks_left == 0) track_next_row(s, t);
    }
    s->tick_count++;
    hist_record(s);
}

/* ----------------------------------------------------------- commands */

static void push(pt_seq_t *s, int op, int a, int b, int c)
{
    uint32_t wr = s->cmd_wr;
    if (wr - s->cmd_rd >= PT_CMD_RING) return; /* full: drop, the UI retries */
    s->cmd[wr % PT_CMD_RING].op = (uint8_t)op;
    s->cmd[wr % PT_CMD_RING].a = (int16_t)a;
    s->cmd[wr % PT_CMD_RING].b = (int16_t)b;
    s->cmd[wr % PT_CMD_RING].c = (int16_t)c;
    s->cmd_wr = wr + 1;
}

static void start_clock(pt_seq_t *s)
{
    s->playing = 1;
    s->tick_count = 0;
    s->acc_fp = 0;
    s->samples_to_tick = 0; /* the first tick fires on the next sample */
    s->ext_seen = s->ext_pulses;
}

static void stop_all(pt_seq_t *s)
{
    int t;
    for (t = 0; t < PT_TRACKS; t++) {
        voice_off(s, t);
        track_reset_runtime(&s->t[t]);
        s->t[t].active = 0;
        s->t[t].cue_row = -1;
        s->t[t].ticks_left = 0;
    }
    s->cue_row_all = -1;
    s->cue_scene = -1;
    s->playing = 0;
}

static void run_cmd(pt_seq_t *s, const pt_cmd_t *c)
{
    int t;
    switch (c->op) {
    case PT_CMD_PLAY_SONG:
        stop_all(s);
        for (t = 0; t < PT_TRACKS; t++) {
            s->t[t].groove = s->song->groove;
            load_song_row(s, t, c->a);
        }
        start_clock(s);
        break;
    case PT_CMD_PLAY_CHAIN:
        stop_all(s);
        s->t[c->a].groove = s->song->groove;
        s->t[c->a].loop_mode = PT_LOOP_CHAIN;
        load_chain(s, c->a, c->b);
        start_clock(s);
        break;
    case PT_CMD_PLAY_PHRASE:
        stop_all(s);
        {
            pt_seq_track_t *tr = &s->t[c->a];
            tr->groove = s->song->groove;
            tr->loop_mode = PT_LOOP_PHRASE;
            tr->chain = PT_NONE;
            tr->phrase = (uint8_t)c->b;
            tr->row = 0; tr->transpose = 0; tr->active = 1; tr->ticks_left = 0;
        }
        start_clock(s);
        break;
    case PT_CMD_STOP: stop_all(s); break;
    case PT_CMD_CUE_TRACK:
        if (!s->playing) { stop_all(s); start_clock(s); }
        s->t[c->a].cue_row = c->b;
        s->t[c->a].cue_quant = (uint8_t)s->song->live_quantize;
        if (!s->t[c->a].active) land_cue(s, c->a);
        break;
    case PT_CMD_CUE_ROW:
    case PT_CMD_CUE_SCENE: {
        int row = c->a;
        if (c->op == PT_CMD_CUE_SCENE) { row = s->song->scene[c->b].song_row; s->cue_scene = c->b; }
        if (!s->playing) { stop_all(s); s->cue_scene = c->op == PT_CMD_CUE_SCENE ? c->b : -1; start_clock(s); }
        s->cue_row_all = row;
        for (t = 0; t < PT_TRACKS; t++) {
            s->t[t].cue_row = (int16_t)row;
            s->t[t].cue_quant = (uint8_t)s->song->live_quantize;
        }
        {
            int any_active = 0;
            for (t = 0; t < PT_TRACKS; t++) if (s->t[t].active) any_active = 1;
            if (!any_active) for (t = 0; t < PT_TRACKS; t++) land_cue(s, t);
        }
        break;
    }
    case PT_CMD_MUTE: s->t[c->a].mute = (uint8_t)c->b; break;
    case PT_CMD_SOLO: s->t[c->a].solo = (uint8_t)c->b; break;
    case PT_CMD_CLEAR_MUTES: for (t = 0; t < PT_TRACKS; t++) { s->t[t].mute = 0; s->t[t].solo = 0; } s->scene_mute = 0; break;
    case PT_CMD_GROUP_MASK: s->group_mute = (uint8_t)c->a; break;
    case PT_CMD_BPM: s->bpm = (uint16_t)clampi(c->a, PT_BPM_MIN, PT_BPM_MAX); s->song->bpm = s->bpm; recalc(s); break;
    case PT_CMD_NOTE_PREVIEW: {
        pt_seq_track_t *tr = &s->t[c->a];
        if (tr->active) break;  /* never step on a playing track */
        tr->inst = (uint8_t)c->b;
        trigger(s, c->a, c->c & 0xFF, (c->c >> 8) & 0x7F, 1);
        break;
    }
    case PT_CMD_NOTE_PREVIEW_OFF: if (!s->t[c->a].active) voice_off(s, c->a); break;
    default: break;
    }
}

static void drain_cmds(pt_seq_t *s)
{
    while (s->cmd_rd != s->cmd_wr) {
        pt_cmd_t c = s->cmd[s->cmd_rd % PT_CMD_RING];
        s->cmd_rd++;
        run_cmd(s, &c);
    }
}

/* ---------------------------------------------------------- audio side */

int pt_seq_slice(pt_seq_t *s, int max)
{
    int n;
    if (max <= 0) return 0;
    drain_cmds(s);
    if (!s->playing) { s->sample_pos += (uint32_t)max; update_mutes(s); return max; }
    if (s->ext_follow) {
        /* one pulse = one tick; fire whatever arrived */
        while (s->ext_seen != s->ext_pulses) { s->ext_seen++; do_tick(s); }
        s->sample_pos += (uint32_t)max;
        return max;
    }
    while (s->samples_to_tick == 0) {
        do_tick(s);
        schedule_next_tick(s);
    }
    n = (int)(s->samples_to_tick < (uint32_t)max ? s->samples_to_tick : (uint32_t)max);
    s->samples_to_tick -= (uint32_t)n;
    s->sample_pos += (uint32_t)n;
    return n;
}

void pt_seq_advance(pt_seq_t *s, int frames)
{
    while (frames > 0) frames -= pt_seq_slice(s, frames);
}

/* ------------------------------------------------------------- UI side */

void pt_seq_init(pt_seq_t *s, pt_song_t *song)
{
    int t;
    uint8_t *b = (uint8_t *)s;
    for (t = 0; t < (int)sizeof *s; t++) b[t] = 0;
    s->song = song;
    s->rng = 0x12345678u;
    s->cue_row_all = -1;
    s->cue_scene = -1;
    for (t = 0; t < PT_TRACKS; t++) {
        s->t[t].inst = PT_NONE;
        s->t[t].note = PT_NONE;
        s->t[t].chain = PT_NONE;
        s->t[t].phrase = PT_NONE;
        s->t[t].cue_row = -1;
        s->t[t].tbl_vol = 0xFF;
    }
    s->bpm = song->bpm;
    if (s->bpm < PT_BPM_MIN || s->bpm > PT_BPM_MAX) s->bpm = 120;
    recalc(s);
    if (!g_seq) g_seq = s;
}

void pt_seq_set_global(pt_seq_t *s) { g_seq = s; }

void pt_seq_play_song(pt_seq_t *s, int row) { push(s, PT_CMD_PLAY_SONG, clampi(row, 0, PT_SONG_ROWS - 1), 0, 0); }
void pt_seq_play_chain(pt_seq_t *s, int track, int chain) { if (track >= 0 && track < PT_TRACKS) push(s, PT_CMD_PLAY_CHAIN, track, chain, 0); }
void pt_seq_play_phrase(pt_seq_t *s, int track, int phrase) { if (track >= 0 && track < PT_TRACKS && phrase >= 0 && phrase < PT_PHRASES) push(s, PT_CMD_PLAY_PHRASE, track, phrase, 0); }
void pt_seq_stop(pt_seq_t *s) { push(s, PT_CMD_STOP, 0, 0, 0); }
void pt_seq_cue_track(pt_seq_t *s, int track, int row) { if (track >= 0 && track < PT_TRACKS) push(s, PT_CMD_CUE_TRACK, track, clampi(row, 0, PT_SONG_ROWS - 1), 0); }
void pt_seq_cue_row(pt_seq_t *s, int row) { push(s, PT_CMD_CUE_ROW, clampi(row, 0, PT_SONG_ROWS - 1), 0, 0); }
void pt_seq_cue_scene(pt_seq_t *s, int scene) { if (scene >= 0 && scene < PT_SCENES) push(s, PT_CMD_CUE_SCENE, 0, scene, 0); }
void pt_seq_set_mute(pt_seq_t *s, int track, int on) { if (track >= 0 && track < PT_TRACKS) push(s, PT_CMD_MUTE, track, on ? 1 : 0, 0); }
void pt_seq_set_solo(pt_seq_t *s, int track, int on) { if (track >= 0 && track < PT_TRACKS) push(s, PT_CMD_SOLO, track, on ? 1 : 0, 0); }
void pt_seq_clear_mutes(pt_seq_t *s) { push(s, PT_CMD_CLEAR_MUTES, 0, 0, 0); }
void pt_seq_set_group_mask(pt_seq_t *s, uint8_t mask) { push(s, PT_CMD_GROUP_MASK, mask, 0, 0); }
void pt_seq_set_bpm(pt_seq_t *s, int bpm) { push(s, PT_CMD_BPM, clampi(bpm, PT_BPM_MIN, PT_BPM_MAX), 0, 0); }
void pt_seq_preview(pt_seq_t *s, int track, int inst, int note, int vel)
{
    if (track < 0 || track >= PT_TRACKS || inst < 0 || inst >= PT_INSTRUMENTS) return;
    push(s, PT_CMD_NOTE_PREVIEW, track, inst, (clampi(note, 0, 127)) | (clampi(vel, 1, 127) << 8));
}
void pt_seq_preview_off(pt_seq_t *s, int track) { if (track >= 0 && track < PT_TRACKS) push(s, PT_CMD_NOTE_PREVIEW_OFF, track, 0, 0); }
void pt_seq_set_ext_follow(pt_seq_t *s, int on) { s->ext_follow = on ? 1 : 0; }

/* ---------------------------------------------------------- ext clock */

void pt_seq_ext_clock(uint32_t us)
{
    pt_seq_t *s = g_seq;
    uint32_t d;
    if (!s) return;
    d = us - s->ext_last_us;
    s->ext_last_us = us;
    if (s->ext_pulses > 0 && d > 500 && d < 200000) {
        if (s->ext_period_us == 0) s->ext_period_us = d;
        else s->ext_period_us = (s->ext_period_us * 7 + d) / 8;
        if (s->ext_follow) {
            /* display tempo: 60e6 / (period * 24) */
            uint32_t bpm = 2500000u / s->ext_period_us;
            s->bpm = (uint16_t)clampi((int)bpm, PT_BPM_MIN, PT_BPM_MAX);
        }
    }
    s->ext_pulses++;
}

void pt_seq_ext_start(void)
{
    if (!g_seq) return;
    g_seq->ext_pulses = 0;
    g_seq->ext_period_us = 0;
    pt_seq_play_song(g_seq, 0);
}

void pt_seq_ext_stop(void) { if (g_seq) pt_seq_stop(g_seq); }

/* ------------------------------------------------------------- readers */

uint32_t pt_seq_bar(const pt_seq_t *s) { return s->tick_count / PT_TICKS_PER_BAR; }
int pt_seq_beat(const pt_seq_t *s) { return (int)((s->tick_count / PT_TICKS_PER_BEAT) % 4); }

int pt_trk_track_kind(int track)
{
    if (!g_seq || track < 0 || track >= PT_TRACKS) return PT_KIND_KEYS;
    return g_seq->song->track_kind[track];
}
