/* trk_seq_test.c: sequencer timing to the sample, cues on bar / chain end /
 * now, grooves, external clock, HOP FF, song loop back and mutes. */
#ifdef PT_TRK_TEST
#include "trk/seq.h"
#include "trk_test.h"

static pt_song_t song;
static pt_seq_t seq;

/* 120 BPM: 1000 samples per tick, 6000 per straight step. */
#define TICK 1000
#define STEP 6000

static void note_every_step(int phrase, int midi, int inst)
{
    int r;
    for (r = 0; r < PT_STEPS; r++) {
        song.phrase[phrase].step[r].note = PT_NOTE_FROM_MIDI(midi);
        song.phrase[phrase].step[r].inst = (uint8_t)inst;
        song.phrase[phrase].step[r].vel = 0x60;
    }
}

static void setup(void)
{
    pt_song_init(&song);
    song.bpm = 120;
    song.inst[0].used = 1; song.inst[0].kind = PT_KIND_KEYS;
    song.inst[1].used = 1; song.inst[1].kind = PT_KIND_DRUM;
    note_every_step(1, 60, 0);
    note_every_step(2, 72, 0);
    song.chain[1].phrase[0] = 1; song.chain[1].phrase[1] = 1;   /* 2 phrases = 2 bars */
    song.chain[2].phrase[0] = 2;
    song.song[0][0] = 1;
    song.song[1][0] = 2;
    pt_seq_init(&seq, &song);
    pt_seq_set_global(&seq);
    trk_ev_reset();
    trk_ev_clock_src = &seq.sample_pos;
}

static void run(int samples)
{
    while (samples > 0) { int n = samples > 64 ? 64 : samples; pt_seq_advance(&seq, n); samples -= n; }
}

/* sample stamp of the k-th note on of a given pitch */
static long on_sample(int midi, int k)
{
    int i;
    for (i = 0; i < trk_ev_n; i++)
        if (trk_ev[i].type == EV_ON && trk_ev[i].note == midi && k-- == 0) return (long)trk_ev[i].sample;
    return -1;
}

int main(void)
{
    int i;

    SECTION("tick length");
    setup();
    CHECK_EQ(pt_seq_samples_per_tick(&seq), TICK);
    pt_seq_set_bpm(&seq, 300); run(64);
    CHECK_EQ(pt_seq_samples_per_tick(&seq), 400);
    pt_seq_set_bpm(&seq, 40); run(64);
    CHECK_EQ(pt_seq_samples_per_tick(&seq), 3000);

    SECTION("notes land on the exact sample, 64 frame blocks");
    setup();
    pt_seq_play_song(&seq, 0);
    run(2 * PT_TICKS_PER_BAR * TICK);          /* two bars */
    CHECK_EQ(trk_ev_count(EV_ON), 32);
    for (i = 0; i < 32; i++) CHECK_EQ(on_sample(60, i), (long)i * STEP);
    CHECK_EQ(seq.tick_count, 192);
    CHECK_EQ(pt_seq_bar(&seq), 2);

    SECTION("odd block sizes still land on the sample");
    setup();
    pt_seq_play_song(&seq, 0);
    for (i = 0; i < 20000; i += 7) pt_seq_advance(&seq, 7);
    for (i = 0; i < 3; i++) CHECK_EQ(on_sample(60, i), (long)i * STEP);

    SECTION("100 BPM has a fractional tick and never drifts");
    setup();
    song.bpm = 100; pt_seq_init(&seq, &song); trk_ev_reset(); trk_ev_clock_src = &seq.sample_pos;
    pt_seq_play_song(&seq, 0);
    run(48000 * 30);                              /* 30 s: 50 beats = 200 steps */
    CHECK_EQ(trk_ev_count(EV_ON), 200);
    /* step k starts at k * 7200 samples (1200 per tick); the pitch changes
     * when the song moves on to row 1, so look at any note on */
    { const trk_ev_t *e = 0; int idx = 0; for (i = 0; i < 200; i++) { e = trk_ev_find(EV_ON, idx); idx = (int)(e - trk_ev) + 1; }
      CHECK_EQ(e->sample, 199L * 7200); }

    SECTION("cue on the next bar (LIVE QUANTIZE = BAR)");
    setup();
    song.live_quantize = PT_QUANT_BAR;
    pt_seq_play_song(&seq, 0);
    run(10000);
    pt_seq_cue_row(&seq, 1);
    run(2 * PT_TICKS_PER_BAR * TICK - 12000);
    CHECK_EQ(on_sample(72, 0), (long)PT_TICKS_PER_BAR * TICK);   /* bar 2 starts at tick 96 */
    CHECK_EQ(on_sample(60, 16), -1);                            /* row 0 never plays its 17th note */
    CHECK_EQ(seq.t[0].song_row, 1);
    CHECK_EQ(seq.cue_row_all, -1);
    run(PT_TICKS_PER_BAR * TICK + 2000 + 64);                   /* row 2 is empty: back to row 0 */
    CHECK_EQ(seq.t[0].song_row, 0);
    CHECK_EQ(on_sample(60, 16), 2L * PT_TICKS_PER_BAR * TICK);

    SECTION("cue at chain end (default)");
    setup();
    pt_seq_play_song(&seq, 0);
    run(10000);
    pt_seq_cue_track(&seq, 0, 1);
    run(64);                                    /* commands land on the next audio slice */
    CHECK_EQ(seq.t[0].cue_row, 1);
    run(3 * PT_TICKS_PER_BAR * TICK);
    CHECK_EQ(on_sample(72, 0), 2L * PT_TICKS_PER_BAR * TICK);   /* chain 1 is two phrases long */
    CHECK_EQ(on_sample(60, 31), 31L * STEP);

    SECTION("a stopped track cued at chain end joins on the next bar, in step");
    setup();
    note_every_step(3, 84, 0);
    song.chain[3].phrase[0] = 3;
    song.song[1][1] = 3;                        /* track 1 is empty in row 0, so it is stopped */
    pt_seq_play_song(&seq, 0);
    run(10000);                                 /* tick 10, mid bar */
    pt_seq_cue_row(&seq, 1);
    run(3 * PT_TICKS_PER_BAR * TICK);
    CHECK_EQ(on_sample(84, 0), (long)PT_TICKS_PER_BAR * TICK);  /* the downbeat of bar 2, not tick 10 */
    CHECK_EQ(on_sample(72, 0), 2L * PT_TICKS_PER_BAR * TICK);   /* track 0 still finishes its chain */

    SECTION("cue now lands on the next step");
    setup();
    song.live_quantize = PT_QUANT_NOW;
    pt_seq_play_song(&seq, 0);
    run(STEP + 100);
    pt_seq_cue_row(&seq, 1);
    run(4 * STEP);
    CHECK_EQ(on_sample(72, 0), 2L * STEP);

    SECTION("cue a stopped sequencer starts it now");
    setup();
    pt_seq_cue_row(&seq, 1);
    run(64);
    CHECK_EQ(seq.playing, 1);
    CHECK_EQ(on_sample(72, 0), 0);

    SECTION("scene cue applies its mute mask when it lands");
    setup();
    song.live_quantize = PT_QUANT_NOW;
    song.scene[3].used = 1; song.scene[3].song_row = 1; song.scene[3].mute_mask = 0x01;
    song.scene[3].fx_latch = 1u << PT_FX_REVERB_WASH;
    pt_seq_play_song(&seq, 0);
    run(100);
    pt_seq_cue_scene(&seq, 3);
    run(3 * STEP);
    CHECK_EQ(seq.scene_mute, 0x01);
    CHECK_EQ(seq.fx_latch, 1u << PT_FX_REVERB_WASH);
    CHECK(pt_seq_track_muted(&seq, 0));
    CHECK_EQ(on_sample(72, 0), -1);             /* track 0 is muted by the scene */

    SECTION("groove 07 05 swings the steps");
    setup();
    song.groove = 1;                            /* 07 05 from pt_song_init */
    pt_seq_play_song(&seq, 0);
    run(4 * STEP);
    CHECK_EQ(on_sample(60, 0), 0);
    CHECK_EQ(on_sample(60, 1), 7 * TICK);
    CHECK_EQ(on_sample(60, 2), 12 * TICK);
    CHECK_EQ(on_sample(60, 3), 19 * TICK);

    SECTION("groove 00 skips a step, -- loops the groove");
    setup();
    song.groove_list[5].ticks[0] = 6; song.groove_list[5].ticks[1] = 0; song.groove_list[5].ticks[2] = PT_NONE;
    song.groove = 5;
    pt_seq_play_song(&seq, 0);
    run(4 * STEP);
    CHECK_EQ(on_sample(60, 0), 0);
    CHECK_EQ(on_sample(60, 1), STEP);           /* step 1 was skipped: step 2 plays 6 ticks later */
    CHECK_EQ(on_sample(60, 3), 3 * STEP);       /* steps 0 2 4 6 play, 1 3 5 are skipped */
    CHECK_EQ(seq.t[0].row, 7);                  /* step 6 ended, 7 is skipped on the next tick */

    SECTION("external clock: one 24 ppq pulse is one tick");
    setup();
    pt_seq_set_ext_follow(&seq, 1);
    pt_seq_play_song(&seq, 0);
    run(64 * 100);                              /* no pulses: nothing moves */
    CHECK_EQ(seq.tick_count, 0);
    for (i = 0; i < 6; i++) pt_seq_ext_clock(1000u + (uint32_t)i * 20833u);   /* 120 BPM pulses */
    run(64);
    CHECK_EQ(seq.tick_count, 6);
    CHECK_EQ(seq.t[0].row, 1);
    CHECK_EQ(trk_ev_count(EV_ON), 1);
    for (i = 6; i < 96 + 6; i++) pt_seq_ext_clock(1000u + (uint32_t)i * 20833u);
    run(64);
    CHECK_EQ(seq.tick_count, 102);
    CHECK_EQ(pt_seq_bar(&seq), 1);
    CHECK(seq.bpm >= 119 && seq.bpm <= 121);
    pt_seq_ext_stop(); run(64);
    CHECK_EQ(seq.playing, 0);
    pt_seq_ext_start(); run(64);
    CHECK_EQ(seq.playing, 1);

    SECTION("HOP FF stops the track");
    setup();
    song.phrase[1].step[3].fx[0] = PT_FX_HOP; song.phrase[1].step[3].fxv[0] = 0xFF;
    pt_seq_play_song(&seq, 0);
    run(PT_TICKS_PER_BAR * TICK);
    CHECK_EQ(trk_ev_count(EV_ON), 4);
    CHECK_EQ(seq.t[0].active, 0);
    CHECK_EQ(seq.playing, 1);                   /* the clock keeps running */

    SECTION("song loops back to the start of its block");
    setup();
    pt_seq_play_song(&seq, 0);
    run(2 * PT_TICKS_PER_BAR * TICK);           /* chain 1 (2 bars) done -> row 1 */
    CHECK_EQ(seq.t[0].song_row, 1);
    run(PT_TICKS_PER_BAR * TICK + 64);          /* chain 2 (1 bar) done, row 2 empty -> row 0 */
    CHECK_EQ(seq.t[0].song_row, 0);
    CHECK_EQ(on_sample(60, 32), 3L * PT_TICKS_PER_BAR * TICK);

    SECTION("mute, solo and clear");
    setup();
    song.song[0][1] = 2;                        /* track 1 plays 72s */
    pt_seq_play_song(&seq, 0);
    run(STEP);
    pt_seq_set_mute(&seq, 0, 1);
    run(2 * STEP);
    CHECK(pt_seq_track_muted(&seq, 0));
    CHECK_EQ(trk_ev_count(EV_OFF) >= 1, 1);     /* muting released the sounding note */
    {
        int before = trk_ev_count(EV_ON);
        run(2 * STEP);
        CHECK_EQ(trk_ev_count(EV_ON) - before, 2);   /* only track 1 fires */
    }
    pt_seq_set_mute(&seq, 0, 0);
    pt_seq_set_solo(&seq, 1, 1);
    run(2 * STEP);
    CHECK(pt_seq_track_muted(&seq, 0));
    CHECK(!pt_seq_track_muted(&seq, 1));
    pt_seq_clear_mutes(&seq);
    run(64);
    CHECK(!pt_seq_track_muted(&seq, 0));
    pt_seq_set_group_mask(&seq, 1u << PT_KIND_KEYS);
    run(64);
    CHECK(pt_seq_track_muted(&seq, 0));

    SECTION("play chain and play phrase loop on their own track");
    setup();
    pt_seq_play_phrase(&seq, 3, 2);
    run(PT_TICKS_PER_BAR * TICK + 64);
    CHECK_EQ(trk_ev_count(EV_ON), 17);
    CHECK_EQ(trk_ev[0].track, 3);
    CHECK_EQ(seq.t[3].loop_count, 1);
    pt_seq_play_chain(&seq, 2, 2);
    run(64);
    trk_ev_reset();
    run(2 * PT_TICKS_PER_BAR * TICK);
    CHECK_EQ(trk_ev_count(EV_ON), 32);
    CHECK_EQ(seq.t[2].chain, 2);

    SECTION("stop releases voices and resets");
    pt_seq_stop(&seq);
    run(64);
    CHECK_EQ(seq.playing, 0);
    CHECK_EQ(seq.t[2].note, PT_NONE);

    TEST_END("trk_seq_test");
}
#else
int main(void) { return 0; }
#endif
