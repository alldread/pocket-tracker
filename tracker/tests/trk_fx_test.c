/* trk_fx_test.c: every implemented FX command, in a phrase and where it
 * matters in a table. 120 BPM: 1000 samples per tick. */
#ifdef PT_TRK_TEST
#include "trk/seq.h"
#include "trk_test.h"

static pt_song_t song;
static pt_seq_t seq;
#define TICK 1000
#define STEP 6000

static void setup(void)
{
    pt_song_init(&song);
    song.bpm = 120;
    song.inst[0].used = 1; song.inst[0].kind = PT_KIND_KEYS; song.inst[0].volume = 0x60;
    song.inst[1].used = 1; song.inst[1].kind = PT_KIND_BASS;
    song.chain[1].phrase[0] = 1;
    song.song[0][0] = 1;
    pt_seq_init(&seq, &song);
    pt_seq_set_global(&seq);
    trk_ev_reset();
    trk_ev_clock_src = &seq.sample_pos;
}

static pt_step_t *st(int row) { return &song.phrase[1].step[row]; }

static void note(int row, int midi, int inst, int fx, int v)
{
    st(row)->note = PT_NOTE_FROM_MIDI(midi);
    st(row)->inst = (uint8_t)inst;
    st(row)->fx[0] = (uint8_t)fx; st(row)->fxv[0] = (uint8_t)v;
}

static void fx2(int row, int fx, int v) { st(row)->fx[1] = (uint8_t)fx; st(row)->fxv[1] = (uint8_t)v; }

static void play_ticks(int ticks) { pt_seq_play_song(&seq, 0); pt_seq_advance(&seq, ticks * TICK); }
static void run_ticks(int ticks) { pt_seq_advance(&seq, ticks * TICK); }

static int ons(void) { return trk_ev_count(EV_ON); }
static int offs(void) { return trk_ev_count(EV_OFF); }
static long on_at(int k) { const trk_ev_t *e = 0; int i = 0; while (k-- >= 0) { e = trk_ev_find(EV_ON, i); if (!e) return -1; i = (int)(e - trk_ev) + 1; } return (long)e->sample; }
static long off_at(int k) { const trk_ev_t *e = 0; int i = 0; while (k-- >= 0) { e = trk_ev_find(EV_OFF, i); if (!e) return -1; i = (int)(e - trk_ev) + 1; } return (long)e->sample; }
static int pitch_values(int *out, int max)
{
    int i, n = 0;
    for (i = 0; i < trk_ev_n && n < max; i++)
        if (trk_ev[i].type == EV_PARAM && trk_ev[i].param == PT_PARAM_PITCH) out[n++] = trk_ev[i].value;
    return n;
}

int main(void)
{
    int pv[64], n, i;

    SECTION("ARP xy cycles base, +x, +y once per tick; ARC sets the speed");
    setup(); note(0, 60, 0, PT_FX_ARP, 0x37);
    play_ticks(6);
    n = pitch_values(pv, 64);
    CHECK(n >= 5);
    CHECK_EQ(pv[0], 3 * 256); CHECK_EQ(pv[1], 7 * 256); CHECK_EQ(pv[2], 0); CHECK_EQ(pv[3], 3 * 256);
    setup(); note(0, 60, 0, PT_FX_ARP, 0x37); fx2(0, PT_FX_ARC, 0x02);
    play_ticks(6);
    n = pitch_values(pv, 64);
    CHECK_EQ(pv[0], 3 * 256); CHECK_EQ(pv[1], 7 * 256);   /* changes every 2 ticks: fewer sends */
    CHECK(n <= 3);

    SECTION("CHA: 0 never, F always");
    setup(); for (i = 0; i < 16; i++) note(i, 60, 0, PT_FX_CHA, 0x0F);
    play_ticks(96); CHECK_EQ(ons(), 0);
    setup(); for (i = 0; i < 16; i++) note(i, 60, 0, PT_FX_CHA, 0xFF);
    play_ticks(96); CHECK_EQ(ons(), 16);
    setup(); for (i = 0; i < 16; i++) note(i, 60, 0, PT_FX_CHA, 0x8F);
    play_ticks(96); CHECK(ons() > 2 && ons() < 15);

    SECTION("DEL delays the whole row by xx ticks");
    setup(); note(0, 60, 0, PT_FX_DEL, 3);
    play_ticks(12);
    CHECK_EQ(on_at(0), 3 * TICK);

    SECTION("GRV / GGR switch grooves");
    setup(); note(0, 60, 0, PT_FX_GRV, 1); note(1, 60, 0, 0, 0); note(2, 60, 0, 0, 0);
    song.song[0][1] = 1;
    play_ticks(24);
    CHECK_EQ(seq.t[0].groove, 1);
    CHECK_EQ(seq.t[1].groove, 1);     /* both tracks play phrase 1, both got GRV */
    setup(); note(0, 60, 0, PT_FX_GGR, 2);
    play_ticks(1);
    CHECK_EQ(seq.t[5].groove, 2);
    CHECK_EQ(song.groove, 2);

    SECTION("HOP xy: next phrase at row y, HOP FF stops");
    setup(); note(0, 60, 0, PT_FX_HOP, 0x05); note(5, 72, 0, 0, 0);
    song.chain[1].phrase[1] = 1;
    play_ticks(7);
    CHECK_EQ(ons(), 2);
    CHECK_EQ(trk_ev_find(EV_ON, 1)->note, 72);
    CHECK_EQ(seq.t[0].step, 1);
    setup(); note(0, 60, 0, PT_FX_HOP, 0xFF); note(1, 60, 0, 0, 0);
    play_ticks(12); CHECK_EQ(ons(), 1); CHECK_EQ(seq.t[0].active, 0);

    SECTION("INS sets the instrument");
    setup(); note(0, 60, PT_NONE, PT_FX_INS, 1);
    play_ticks(1);
    CHECK_EQ(trk_ev[0].inst, 1); CHECK_EQ(trk_ev[0].kind, PT_KIND_BASS);

    SECTION("KIL / OFF release after xx ticks");
    setup(); note(0, 60, 0, PT_FX_KIL, 2);
    play_ticks(6); CHECK_EQ(off_at(0), 2 * TICK);
    setup(); note(0, 60, 0, PT_FX_OFF, 4);
    play_ticks(6); CHECK_EQ(off_at(0), 4 * TICK);
    setup(); note(0, 60, 0, 0, 0); st(2)->note = PT_NOTE_OFF;
    play_ticks(18); CHECK_EQ(off_at(0), 2 * STEP);   /* a plain OFF step */

    SECTION("RET xy: retrig every y ticks with a volume ramp; x0 = single retrig");
    setup(); note(0, 60, 0, PT_FX_RET, 0x02);
    play_ticks(6); CHECK_EQ(ons(), 3); CHECK_EQ(on_at(1), 2 * TICK); CHECK_EQ(on_at(2), 4 * TICK);
    setup(); note(0, 60, 0, PT_FX_RET, 0xF2);
    play_ticks(6); CHECK(trk_ev_find(EV_ON, 1)->vel > trk_ev[0].vel);   /* F ramps up */
    setup(); note(0, 60, 0, PT_FX_RET, 0x02); st(0)->vel = 0x60;
    play_ticks(6); CHECK(trk_ev_find(EV_ON, 1)->vel < 0x60);           /* 0 ramps down */
    setup(); note(0, 60, 0, PT_FX_RET, 0x30);
    play_ticks(6); CHECK_EQ(ons(), 2); CHECK_EQ(on_at(1), 3 * TICK);

    SECTION("REP repeats the last command with an increment, RTO stops it");
    setup(); note(0, 60, 0, PT_FX_VOL, 0xFC); fx2(0, PT_FX_REP, 0x01);
    note(1, 60, PT_NONE, 0, 0); note(2, 60, PT_NONE, 0, 0); note(3, 60, PT_NONE, PT_FX_RTO, 0xFE);
    play_ticks(24);
    /* VOL FC (-4) then REP +1: -3, -2, then RTO FE caps at -2 */
    CHECK_EQ(trk_ev_last_param(PT_PARAM_VOLUME, 0), 0x60 - 2 - 3 - 4 - 2 + 0);  /* cumulative offsets */

    SECTION("RND randomizes the last command's value within range");
    setup(); note(0, 60, 0, PT_FX_PIT, 0x00); fx2(0, PT_FX_RND, 0x02);
    play_ticks(1);
    n = pitch_values(pv, 64);
    CHECK(n == 0 || (pv[n - 1] >= -2 * 256 && pv[n - 1] <= 2 * 256));

    SECTION("PSL glides to the new note over xx ticks");
    setup(); note(0, 60, 0, PT_FX_PSL, 4); note(1, 72, PT_NONE, 0, 0);
    play_ticks(12);
    n = pitch_values(pv, 64);
    CHECK(n >= 4);
    CHECK_EQ(pv[0], -12 * 256);           /* new note told, pitch held at the old one */
    CHECK_EQ(pv[n - 1], 0);               /* arrived */
    CHECK_EQ(ons(), 2);

    SECTION("PBN bends every tick, up then down");
    setup(); note(0, 60, 0, PT_FX_PBN, 0x10);
    play_ticks(4);
    n = pitch_values(pv, 64);
    CHECK(n >= 3); CHECK(pv[0] > 0); CHECK(pv[1] > pv[0]);
    setup(); note(0, 60, 0, PT_FX_PBN, 0xF0);
    play_ticks(4);
    n = pitch_values(pv, 64);
    CHECK(n >= 3); CHECK(pv[0] < 0);

    SECTION("PVB / PVX wobble the pitch");
    setup(); note(0, 60, 0, PT_FX_PVB, 0x48);
    play_ticks(12);
    n = pitch_values(pv, 64);
    CHECK(n >= 4);
    { int mn = 0, mx = 0; for (i = 0; i < n; i++) { if (pv[i] < mn) mn = pv[i]; if (pv[i] > mx) mx = pv[i]; } CHECK(mn < 0 && mx > 0); }
    setup(); note(0, 60, 0, PT_FX_PVX, 0x48);
    play_ticks(12);
    n = pitch_values(pv, 64);
    { int mx = 0; for (i = 0; i < n; i++) if (pv[i] > mx) mx = pv[i]; CHECK(mx > 600); }

    SECTION("SNG hops the track by xx song rows");
    setup(); song.song[2][0] = 1; note(0, 60, 0, PT_FX_SNG, 0x02);
    play_ticks(7);
    CHECK_EQ(seq.t[0].song_row, 2);

    SECTION("NTH plays the left side on every xth loop");
    setup(); song.chain[1].phrase[0] = 1; note(0, 60, 0, PT_FX_NTH, 0x20);
    play_ticks(96 * 4);
    CHECK_EQ(ons(), 2);                   /* loops 2 and 4 */

    SECTION("TBL / TIC / THO / TBX: tables drive transpose and volume");
    setup();
    song.table[0].row[0].transpose = 0x80 + 12;  song.table[0].row[1].transpose = 0x80 + 0;
    song.table[0].row[1].vol = 0x7F;
    song.inst[0].table_tic = 1;
    note(0, 60, 0, 0, 0);
    play_ticks(3);
    n = pitch_values(pv, 64);
    CHECK(n >= 2); CHECK_EQ(pv[0], 12 * 256); CHECK_EQ(pv[1], 0);
    CHECK(trk_ev_last_param(PT_PARAM_VOLUME, 0) < 0x60);
    setup();
    song.table[0x90].row[0].transpose = 0x80 + 7;
    note(0, 60, 0, PT_FX_TBL, 0x90);
    play_ticks(2);
    n = pitch_values(pv, 64); CHECK(n >= 1); CHECK_EQ(pv[0], 7 * 256);
    CHECK_EQ(song.inst[0].table, 0x90);
    setup();
    song.table[0].row[0].transpose = 0x80 + 1; song.table[0].row[1].transpose = 0x80 + 2;
    note(0, 60, 0, PT_FX_TIC, 0x03);
    play_ticks(5);
    n = pitch_values(pv, 64); CHECK_EQ(n, 2); CHECK_EQ(pv[1], 2 * 256);   /* row 1 only after 3 ticks */
    setup();
    song.table[0].row[5].transpose = 0x80 + 5;
    note(0, 60, 0, PT_FX_THO, 0x05);
    play_ticks(2);
    n = pitch_values(pv, 64); CHECK(n >= 1); CHECK_EQ(pv[0], 5 * 256);
    setup();
    song.table[0xA0].row[0].transpose = 0x80 + 3;
    note(0, 60, 0, PT_FX_TBX, 0xA0);
    play_ticks(2);
    n = pitch_values(pv, 64); CHECK(n >= 1); CHECK_EQ(pv[0], 3 * 256);
    CHECK(seq.t[0].aux.on);
    setup();
    song.table[0].row[0].fx[0] = PT_FX_HOP; song.table[0].row[0].fxv[0] = 0x00;
    song.table[0].row[0].transpose = 0x80 + 2;
    note(0, 60, 0, 0, 0);
    play_ticks(6);
    CHECK_EQ(seq.t[0].tbl.row, 0);        /* HOP 00 pins the table on row 0 */
    setup();
    song.table[0].row[0].transpose = 0x80 + 9; song.table[0].row[0].fx[0] = PT_FX_DEL; song.table[0].row[0].fxv[0] = 2;
    song.table[0].row[1].transpose = 0x80 + 1;
    note(0, 60, 0, 0, 0);
    play_ticks(2);
    n = pitch_values(pv, 64); CHECK_EQ(n, 1);  /* DEL in the table held the head */

    SECTION("TPO sets the tempo, TSP the global transpose");
    setup(); note(0, 60, 0, PT_FX_TPO, 0x8C); note(1, 60, 0, 0, 0);
    play_ticks(1);
    CHECK_EQ(seq.bpm, 140);
    CHECK_EQ(pt_seq_samples_per_tick(&seq), 120000 / 140);
    setup(); note(0, 60, 0, PT_FX_TSP, 0x02); note(1, 60, PT_NONE, 0, 0);
    play_ticks(7);
    CHECK_EQ(song.transpose, 2);
    CHECK_EQ(trk_ev_find(EV_ON, 1)->note, 62);
    song.inst[0].transp = 0;              /* drums style: transposition off */
    setup(); song.inst[0].transp = 0; song.chain[1].transpose[0] = 5; note(0, 60, 0, 0, 0);
    play_ticks(1); CHECK_EQ(trk_ev[0].note, 60);
    setup(); song.chain[1].transpose[0] = 5; note(0, 60, 0, 0, 0);
    play_ticks(1); CHECK_EQ(trk_ev[0].note, 65);

    SECTION("VOL / PIT / FIN are relative offsets");
    setup(); note(0, 60, 0, PT_FX_VOL, 0xF6);
    play_ticks(1); CHECK_EQ(trk_ev_last_param(PT_PARAM_VOLUME, 0), 0x60 - 10);
    setup(); note(0, 60, 0, PT_FX_PIT, 0x03);
    play_ticks(1); n = pitch_values(pv, 64); CHECK(n >= 1); CHECK_EQ(pv[0], 3 * 256);
    setup(); note(0, 60, 0, PT_FX_FIN, 0x40);
    play_ticks(1); n = pitch_values(pv, 64); CHECK(n >= 1); CHECK_EQ(pv[0], 0x40 * 2);
    setup(); note(0, 60, 0, PT_FX_PIT, 0x01); note(1, 60, PT_NONE, PT_FX_PIT, 0x01); note(2, 60, 0, 0, 0);
    play_ticks(13);
    n = pitch_values(pv, 64);
    CHECK_EQ(pv[0], 256);
    { int saw = 0; for (i = 0; i < n; i++) if (pv[i] == 512) saw = 1; CHECK(saw); }   /* accumulated */
    CHECK_EQ(seq.t[0].pitch_fx, 0);                                     /* reset on retrigger */

    SECTION("VT1..VT8 set track mixer levels");
    setup(); note(0, 60, 0, PT_FX_VT3, 0x40);
    play_ticks(1); CHECK_EQ(trk_ev_last_param(PT_PARAM_TRACK_VOL, 2), 0x40);
    CHECK_EQ(song.track_vol[2], 0x40);                                 /* the MIXER fader follows */

    SECTION("parameter commands set the instrument slot, absolute");
    setup(); note(0, 60, 0, PT_FX_PARAM0 + 5, 0x33);
    play_ticks(1);
    CHECK_EQ(song.inst[0].param[5], 0x33);
    CHECK_EQ(trk_ev_last_param(5, 0), 0x33);

    SECTION("velocity column and instrument default volume");
    setup(); note(0, 60, 0, 0, 0); st(0)->vel = 0x20; note(1, 62, PT_NONE, 0, 0);
    play_ticks(7);
    CHECK_EQ(trk_ev[0].vel, 0x20);
    CHECK_EQ(trk_ev_find(EV_ON, 1)->vel, 0x20);   /* a note without velocity keeps the last */
    setup(); note(0, 60, 0, 0, 0);
    play_ticks(1); CHECK_EQ(trk_ev[0].vel, 0x64);  /* a step without a velocity plays at 64 ... */
    CHECK_EQ(trk_ev_last_param(PT_PARAM_VOLUME, 0), 0x60);   /* ... and the instrument's VOLUME (60) is its level */

    SECTION("not yet implemented commands are accepted and ignored");
    setup(); note(0, 60, 0, PT_FX_SCA, 0x12); fx2(0, PT_FX_RMX, 0x34);
    st(0)->fx[2] = PT_FX_NXT; st(0)->fxv[2] = 1;
    play_ticks(6);
    CHECK_EQ(ons(), 1);

    TEST_END("trk_fx_test");
}
#else
int main(void) { return 0; }
#endif
