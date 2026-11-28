/* trk_song_test.c: data model defaults, save/load round trip, corruption
 * checks, slot save through the HAL, helpers. */
#ifdef PT_TRK_TEST
#include "trk/song.h"
#include "trk/seq.h"
#include "trk/app.h"
#include "trk_test.h"

static pt_song_t a, b;
static uint8_t buf[PT_SONG_SAVE_MAX];
static pt_seq_t seq;

static void run_seq(long samples)
{
    while (samples > 0) { int n = samples > 64 ? 64 : (int)samples; pt_seq_advance(&seq, n); samples -= n; }
}

int main(void)
{
    int n, i;
    char s[8];

    SECTION("defaults");
    pt_song_init(&a);
    CHECK_EQ(a.bpm, 120);
    CHECK_EQ(a.groove_list[0].ticks[0], 6);
    CHECK_EQ(a.groove_list[0].ticks[2], PT_NONE);
    CHECK_EQ(a.song[0][0], PT_NONE);
    CHECK_EQ(a.phrase[5].step[3].vel, PT_NONE);
    CHECK_EQ(a.inst[7].table, 7);
    CHECK_EQ(a.inst[7].transp, 1);
    CHECK(sizeof(pt_song_t) < 128 * 1024);
    for (i = 0; i < PT_TRACKS; i++) CHECK_EQ(a.track_vol[i], PT_TRACK_VOL_UNITY);
    for (i = 0; i < PT_MK_COUNT; i++) CHECK_EQ(a.master[i], pt_master_default_byte(i));   /* the shipped knobs */
    for (i = PT_MK_COUNT; i < PT_MASTER_KNOBS; i++) CHECK_EQ(a.master[i], 0);             /* the spare bytes */
    CHECK_EQ(a.master[PT_MK_LEVEL], 0xCC);

    SECTION("save fits one slot and round trips byte for byte");
    pt_song_demo(&a);
    n = pt_song_save(&a, buf, (int)sizeof buf);
    CHECK(n > 0);
    CHECK(n < 256 * 1024);
    fprintf(stderr, "  song file is %d bytes (%d KB)\n", n, n / 1024);
    memset(&b, 0, sizeof b);
    CHECK_EQ(pt_song_load(&b, buf, n), 0);
    CHECK_EQ(memcmp(&a, &b, sizeof a), 0);

    SECTION("a saved scene with content loads as used, even from a song that never marked it");
    a.scene[8].mute_mask = 0x05; a.scene[8].used = 0;         /* an old save: content, no mark */
    a.scene[9].song_row = 4; a.scene[9].used = 0;
    a.scene[10].fx_latch = 1u << PT_FX_LOW_CUT; a.scene[10].used = 0;
    a.scene[11].used = 0;                                      /* truly empty: stays unused */
    n = pt_song_save(&a, buf, (int)sizeof buf);
    CHECK(n > 0);
    CHECK_EQ(pt_song_load(&b, buf, n), 0);
    CHECK(b.scene[8].used); CHECK(b.scene[9].used); CHECK(b.scene[10].used);
    CHECK(!b.scene[11].used);
    a.scene[8].mute_mask = 0; a.scene[9].song_row = 0; a.scene[10].fx_latch = 0;

    SECTION("the demo LEAD is a SYNTH with the hardware synth's knobs");
    CHECK_EQ(a.inst[6].kind, PT_KIND_SYNTH);
    CHECK_EQ(a.track_kind[6], PT_KIND_SYNTH);
    CHECK(strcmp(pt_param_name(PT_KIND_SYNTH, 0), "OS1") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_SYNTH, 9), "CUT") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_SYNTH, 15), "REL") == 0);
    CHECK_EQ(a.inst[6].param[9], 0x99);     /* cutoff: the demo lead, opened for presence in the 2026-10-21 mix pass */
    CHECK_EQ(a.inst[6].param[14], 0xB2);    /* sustain 0.70 */

    SECTION("the INSTRUMENT list labels follow each engine's knob order (run_snd.sh checks them against snd/)");
    CHECK(strcmp(pt_param_name(PT_KIND_DRUM, 0), "TUN") == 0);      /* snd_drums.c: tune decay tone level pan send */
    CHECK(strcmp(pt_param_name(PT_KIND_DRUM, 2), "TON") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_DRUM, 5), "SND") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_DRUM, 6), PT_PARAM_LABEL_NONE) == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_BASS, 0), "CUT") == 0);      /* snd_bass.c: cutoff res env decay glide sub wave drive level send chorus */
    CHECK(strcmp(pt_param_name(PT_KIND_BASS, 4), "GLD") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_BASS, 10), "CHO") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_KEYS, 0), "TAB") == 0);      /* snd_keys.c: table morph unison tone env cutoff res level send chorus engine */
    CHECK(strcmp(pt_param_name(PT_KIND_KEYS, 5), "CUT") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_KEYS, 10), "ENG") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_SAMPLE, 1), "FNE") == 0);    /* snd_sample.c: tune fine level pan choke loop gate decay */
    CHECK(strcmp(pt_param_name(PT_KIND_SAMPLE, 7), "DEC") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_SAMPLE, 8), PT_PARAM_LABEL_NONE) == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_MIDI_OUT, 0), "CCA") == 0);
    CHECK(strcmp(pt_param_name(PT_KIND_DRUM, 16), "???") == 0);
    /* every slot of every kind has a label of one to three letters, and none spells an FX command
     * (the phrase's FX column shows P0..PF by this label, so TBL / FIN / DEL / VOL would mislead) */
    {
        int kind, p, f, bad_len = 0, clash = 0;
        for (kind = 0; kind < PT_KIND_COUNT; kind++)
            for (p = 0; p < PT_INST_PARAMS; p++) {
                const char *l = pt_param_name(kind, p);
                if (!l[0] || strlen(l) > 3) bad_len++;
                for (f = 1; f < PT_FX_COUNT_BASE; f++) { pt_fx_name((uint8_t)f, kind, s); if (strcmp(s, l) == 0) clash++; }
            }
        CHECK_EQ(bad_len, 0);
        CHECK_EQ(clash, 0);
    }

    SECTION("the demo: ten rows of four bar chains on every track, six scenes");
    for (i = 0; i < 10; i++) {
        int t;
        for (t = 0; t < PT_TRACKS; t++) {
            int c = a.song[i][t], k;
            CHECK(c != PT_NONE);                 /* a rest is the silent chain 0E, never a gap */
            for (k = 0; k < 4; k++) CHECK(a.chain[c].phrase[k] != PT_NONE);
            for (k = 4; k < PT_CHAIN_LEN; k++) CHECK_EQ(a.chain[c].phrase[k], PT_NONE);
        }
    }
    for (i = 0; i < PT_TRACKS; i++) CHECK_EQ(a.song[10][i], PT_NONE);
    CHECK_EQ(a.bpm, 128);
    CHECK_EQ(a.song[0][1], 0x0E);                /* the clap rests through the intro */
    CHECK_EQ(a.song[9][0], 0x02);
    CHECK_EQ(a.scene[0].song_row, 0); CHECK_EQ(a.scene[1].song_row, 2); CHECK_EQ(a.scene[2].song_row, 3);
    CHECK_EQ(a.scene[3].song_row, 5); CHECK_EQ(a.scene[4].song_row, 7); CHECK_EQ(a.scene[5].song_row, 9);
    CHECK(strcmp(a.scene[3].name, "BREAK") == 0);
    CHECK(!a.scene[6].used);
    for (i = 0; i < 6; i++) CHECK_EQ(a.scene[i].mute_mask, 0);
    CHECK_EQ(a.scene[3].fx_latch, 1u << PT_FX_REVERB_WASH);   /* BREAK keeps a wash on */

    SECTION("the demo's drum slots play the pad of slot mod 9");
    CHECK_EQ(pt_drum_pad_of(0), 0); CHECK_EQ(pt_drum_pad_of(1), 1); CHECK_EQ(pt_drum_pad_of(3), 3);
    CHECK_EQ(pt_drum_pad_of(11), 2); CHECK(strcmp(a.inst[11].name, "CLAP") == 0);
    CHECK_EQ(pt_drum_pad_of(13), 4); CHECK(strcmp(a.inst[13].name, "OPENHAT") == 0);
    CHECK_EQ(pt_drum_pad_of(17), 8); CHECK(strcmp(a.inst[17].name, "CRASH") == 0);
    CHECK_EQ(a.inst[11].kind, PT_KIND_DRUM); CHECK_EQ(a.inst[13].kind, PT_KIND_DRUM); CHECK_EQ(a.inst[17].kind, PT_KIND_DRUM);
    CHECK_EQ(pt_drum_inst_for_pad(&a, 2), 11);
    CHECK_EQ(pt_drum_inst_for_pad(&a, 4), 13);
    CHECK_EQ(pt_drum_inst_for_pad(&a, 8), 17);

    SECTION("the demo plays start to finish and stops by itself");
    {
        /* 10 rows x 4 bars at 128 BPM: 120000 / 128 samples per tick */
        long bar = (long)PT_TICKS_PER_BAR * 120000L / 128;
        pt_seq_init(&seq, &a);
        pt_seq_set_global(&seq);
        trk_ev_reset();
        pt_seq_play_song(&seq, 0);
        run_seq(39 * bar + bar / 2);             /* halfway through the last bar */
        for (i = 0; i < PT_TRACKS; i++) { CHECK(seq.t[i].active); CHECK_EQ(seq.t[i].song_row, 9); }
        run_seq(bar + bar / 2);                  /* the song plus a bar */
        for (i = 0; i < PT_TRACKS; i++) CHECK_EQ(seq.t[i].active, 0);
        pt_seq_stop(&seq);
        pt_seq_advance(&seq, 64);
    }

    SECTION("MIX CHECK: the demo's sounds, 23 full rows, each sound alone then layered, stops by itself");
    {
        long bar = (long)PT_TICKS_PER_BAR * 120000L / 128;
        static const uint8_t at_row[15] = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 17, 18, 19, 20, 21, 22 };
        pt_song_mixcheck(&b);
        CHECK(strcmp(b.name, "MIX CHECK") == 0);
        CHECK_EQ(b.bpm, 128);
        CHECK_EQ(memcmp(b.inst, a.inst, sizeof b.inst), 0);            /* the same sounds as POCKET HOUSE */
        CHECK_EQ(memcmp(b.chain, a.chain, sizeof b.chain), 0);          /* and the same chains and phrases */
        CHECK_EQ(memcmp(b.phrase, a.phrase, sizeof b.phrase), 0);
        CHECK_EQ(memcmp(b.track_kind, a.track_kind, sizeof b.track_kind), 0);
        for (i = 0; i < PT_MK_COUNT; i++) CHECK_EQ(b.master[i], pt_master_default_byte(i));
        for (i = 0; i < 23; i++) {
            int t;
            for (t = 0; t < PT_TRACKS; t++) {
                int c = b.song[i][t], k;
                CHECK(c != PT_NONE);
                for (k = 0; k < 4; k++) CHECK(b.chain[c].phrase[k] != PT_NONE);
            }
        }
        for (i = 0; i < PT_TRACKS; i++) CHECK_EQ(b.song[23][i], PT_NONE);
        CHECK_EQ(b.song[0][0], 0x01); CHECK_EQ(b.song[0][2], 0x0E);          /* the kick alone */
        CHECK_EQ(b.song[2][2], 0x08); CHECK_EQ(b.song[4][4], 0x06);          /* then the bass, the hats */
        CHECK_EQ(b.song[6][1], 0x03); CHECK_EQ(b.song[8][3], 0x09);          /* the clap, the keys */
        CHECK_EQ(b.song[10][6], 0x0B); CHECK_EQ(b.song[12][7], 0x0A);        /* the lead, the pad */
        CHECK_EQ(b.song[14][5], 0x05); CHECK_EQ(b.song[15][5], 0x0E);        /* everything, a crash on the first row */
        CHECK_EQ(b.song[16][0], 0x01); CHECK_EQ(b.song[16][2], 0x0E);        /* the kick alone again */
        CHECK_EQ(b.song[17][2], 0x08); CHECK_EQ(b.song[17][0], 0x0E);        /* the bass alone */
        CHECK_EQ(b.song[21][6], 0x0B); CHECK_EQ(b.song[21][7], 0x0E);        /* the lead alone */
        CHECK_EQ(b.song[22][7], 0x0C); CHECK_EQ(b.song[22][0], 0x0F);        /* the pad alone, every track ends */
        for (i = 0; i < 15; i++) {
            CHECK(b.scene[i].used);
            CHECK_EQ(b.scene[i].song_row, at_row[i]);
            CHECK_EQ(b.scene[i].mute_mask, 0); CHECK_EQ(b.scene[i].fx_latch, 0);
        }
        CHECK(strcmp(b.scene[0].name, "KICK") == 0);
        CHECK(strcmp(b.scene[1].name, "+BASS") == 0);
        CHECK(strcmp(b.scene[7].name, "ALL") == 0);
        CHECK(strcmp(b.scene[8].name, "KICK ALONE") == 0);
        CHECK(strcmp(b.scene[14].name, "PAD ALONE") == 0);
        CHECK(!b.scene[15].used);
        CHECK_EQ(pt_song_find_free_chain(&b), 0x10);
        CHECK_EQ(pt_song_find_free_inst(&b), 10);
        /* 23 rows x 4 bars: every track is still going halfway through the last bar, and all stop
         * within a bar after it */
        pt_seq_init(&seq, &b);
        pt_seq_set_global(&seq);
        trk_ev_reset();
        pt_seq_play_song(&seq, 0);
        run_seq(91 * bar + bar / 2);
        for (i = 0; i < PT_TRACKS; i++) { CHECK(seq.t[i].active); CHECK_EQ(seq.t[i].song_row, 22); }
        run_seq(bar + bar / 2);
        for (i = 0; i < PT_TRACKS; i++) CHECK_EQ(seq.t[i].active, 0);
        pt_seq_stop(&seq);
        pt_seq_advance(&seq, 64);
        pt_seq_init(&seq, &a);
        pt_seq_set_global(&seq);
        /* it saves and loads like any song */
        n = pt_song_save(&b, buf, (int)sizeof buf);
        CHECK(n > 0);
        {
            static pt_song_t c;
            memset(&c, 0, sizeof c);
            CHECK_EQ(pt_song_load(&c, buf, n), 0);
            CHECK_EQ(memcmp(&b, &c, sizeof b), 0);
        }
        n = pt_song_save(&a, buf, (int)sizeof buf);
        CHECK(n > 0);
    }

    SECTION("corruption and wrong headers are refused, song untouched");
    pt_song_demo(&b);
    buf[100] ^= 0x55;
    CHECK(pt_song_load(&b, buf, n) < 0);
    buf[100] ^= 0x55;
    CHECK_EQ(memcmp(&a, &b, sizeof a), 0);
    buf[0] ^= 1;
    CHECK_EQ(pt_song_load(&b, buf, n), -2);
    buf[0] ^= 1;
    buf[4] = 0x7F;                       /* version */
    CHECK_EQ(pt_song_load(&b, buf, n), -3);
    buf[4] = PT_SONG_FORMAT_VERSION;
    CHECK(pt_song_load(&b, buf, n - 10) < 0);   /* truncated */
    CHECK(pt_song_save(&a, buf, 100) < 0);      /* buffer too small */
    CHECK_EQ(pt_song_load(&b, buf, n), 0);

    SECTION("the master knobs save with the song (format 4) and round trip");
    {
        a.master[PT_MK_DUCK] = 0x12; a.master[PT_MK_WIDE] = 0x00; a.master[PT_MASTER_KNOBS - 1] = 0x77;
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);
        CHECK_EQ(buf[4], 4); CHECK_EQ(buf[5], 0);
        memset(&b, 0, sizeof b);
        CHECK_EQ(pt_song_load(&b, buf, n), 0);
        CHECK_EQ(b.master[PT_MK_DUCK], 0x12); CHECK_EQ(b.master[PT_MK_WIDE], 0x00); CHECK_EQ(b.master[PT_MASTER_KNOBS - 1], 0x77);
        CHECK_EQ(memcmp(&a, &b, sizeof a), 0);
        a.master[PT_MK_DUCK] = pt_master_default_byte(PT_MK_DUCK); a.master[PT_MK_WIDE] = pt_master_default_byte(PT_MK_WIDE);
        a.master[PT_MASTER_KNOBS - 1] = 0;
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);
    }

    SECTION("a version 3 file (before the master knobs) still loads, knobs at the shipped bytes");
    {
        /* a v3 payload is the v4 one without the 24 master bytes at the end */
        uint32_t crc;
        int m = n - PT_MASTER_KNOBS, pl = m - 16;
        a.track_vol[3] = 0x40;
        a.master[PT_MK_GLUE] = 0x05;
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);
        buf[4] = 3; buf[5] = 0;
        buf[8] = (uint8_t)pl; buf[9] = (uint8_t)(pl >> 8); buf[10] = (uint8_t)(pl >> 16); buf[11] = (uint8_t)(pl >> 24);
        crc = pt_crc32(buf + 16, pl);
        buf[12] = (uint8_t)crc; buf[13] = (uint8_t)(crc >> 8); buf[14] = (uint8_t)(crc >> 16); buf[15] = (uint8_t)(crc >> 24);
        pt_song_init(&b);
        b.master[PT_MK_GLUE] = 0x33; b.master[PT_MASTER_KNOBS - 1] = 0x44;
        CHECK_EQ(pt_song_load(&b, buf, m), 0);
        CHECK_EQ(b.track_vol[3], 0x40);                        /* the v3 fader still reads */
        for (i = 0; i < PT_MK_COUNT; i++) CHECK_EQ(b.master[i], pt_master_default_byte(i));
        for (i = PT_MK_COUNT; i < PT_MASTER_KNOBS; i++) CHECK_EQ(b.master[i], 0);
        CHECK_EQ(b.inst[6].param[9], a.inst[6].param[9]);
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);   /* back to v4: GLUE 05 round trips */
        CHECK_EQ(pt_song_load(&b, buf, n), 0);
        CHECK_EQ(b.master[PT_MK_GLUE], 0x05);
        a.track_vol[3] = PT_TRACK_VOL_UNITY; a.master[PT_MK_GLUE] = pt_master_default_byte(PT_MK_GLUE);
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);
    }

    SECTION("a version 2 file (before the mixer) still loads, faders at unity");
    {
        /* a v2 payload is the v4 one without the 8 track_vol bytes and the 24 master bytes at the end */
        uint32_t crc;
        int m = n - PT_TRACKS - PT_MASTER_KNOBS, pl = m - 16;
        a.track_vol[3] = 0x40;
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);
        buf[4] = 2; buf[5] = 0;
        buf[8] = (uint8_t)pl; buf[9] = (uint8_t)(pl >> 8); buf[10] = (uint8_t)(pl >> 16); buf[11] = (uint8_t)(pl >> 24);
        crc = pt_crc32(buf + 16, pl);
        buf[12] = (uint8_t)crc; buf[13] = (uint8_t)(crc >> 8); buf[14] = (uint8_t)(crc >> 16); buf[15] = (uint8_t)(crc >> 24);
        pt_song_init(&b);
        b.track_vol[3] = 0x11;
        CHECK_EQ(pt_song_load(&b, buf, m), 0);
        CHECK_EQ(b.track_vol[3], PT_TRACK_VOL_UNITY);
        for (i = 0; i < PT_MK_COUNT; i++) CHECK_EQ(b.master[i], pt_master_default_byte(i));
        CHECK_EQ(b.inst[6].param[9], a.inst[6].param[9]);
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);   /* back to v4, fader 40 round trips */
        CHECK_EQ(pt_song_load(&b, buf, n), 0);
        CHECK_EQ(b.track_vol[3], 0x40);
        a.track_vol[3] = PT_TRACK_VOL_UNITY;
        CHECK_EQ(pt_song_save(&a, buf, (int)sizeof buf), n);
    }

    SECTION("slot save / load through the HAL");
    trk_hal_reset();
    CHECK_EQ(pt_song_save_slot(&a, 3), 0);
    CHECK_EQ(trk_hal_slot_len(3), n);
    pt_song_init(&b);
    CHECK_EQ(pt_song_load_slot(&b, 3), 0);
    CHECK_EQ(memcmp(&a, &b, sizeof a), 0);
    CHECK(pt_song_load_slot(&b, 4) < 0);        /* empty slot */

    SECTION("names and helpers");
    pt_note_name(PT_NOTE_FROM_MIDI(60), s); CHECK_EQ(strcmp(s, "C-4"), 0);
    pt_note_name(PT_NOTE_FROM_MIDI(61), s); CHECK_EQ(strcmp(s, "C#4"), 0);
    pt_note_name(PT_NOTE_FROM_MIDI(0), s);  CHECK_EQ(strcmp(s, "C-<"), 0);
    pt_note_name(PT_NOTE_OFF, s);           CHECK_EQ(strcmp(s, "OFF"), 0);
    pt_note_name(PT_NOTE_NONE, s);          CHECK_EQ(strcmp(s, "---"), 0);
    pt_fx_name(PT_FX_ARP, PT_KIND_KEYS, s); CHECK_EQ(strcmp(s, "ARP"), 0);
    pt_fx_name(PT_FX_PARAM0, PT_KIND_KEYS, s); CHECK_EQ(strcmp(s, "TAB"), 0);   /* keys P0 is the wavetable; cutoff is P5 */
    pt_fx_name(PT_FX_PARAM0, PT_KIND_DRUM, s); CHECK_EQ(strcmp(s, "TUN"), 0);   /* a drum's P0 is its tune */
    CHECK_EQ(pt_fx_step(PT_FX_COUNT_BASE - 1, 1), PT_FX_PARAM0);
    CHECK_EQ(pt_fx_step(PT_FX_PARAM0, -1), PT_FX_COUNT_BASE - 1);
    CHECK_EQ(pt_fx_step(0, -1), 0);
    CHECK(pt_fx_implemented(PT_FX_RET));
    CHECK(!pt_fx_implemented(PT_FX_SCA));
    for (i = 0; i < PT_FX_COUNT_BASE; i++) CHECK(pt_fx_help((uint8_t)i)[0] != 0);
    pt_hex2(0xA5, s); CHECK_EQ(strcmp(s, "A5"), 0);

    SECTION("used / free helpers");
    CHECK(pt_song_chain_used(&a, 1) > 0);
    CHECK_EQ(pt_song_chain_used(&a, 0x40), 0);
    CHECK(pt_song_chain_empty(&a, 0));
    CHECK(!pt_song_chain_empty(&a, 1));
    CHECK(pt_song_phrase_used(&a, 1) >= 2);
    CHECK(!pt_song_phrase_empty(&a, 1));
    CHECK(pt_song_phrase_empty(&a, 0x80));
    CHECK_EQ(pt_song_find_free_chain(&a), 0x10);   /* the demo uses chains 01..0F */
    CHECK_EQ(pt_song_find_free_phrase(&a), 2);     /* phrases 01 and 03 are the kick */
    CHECK_EQ(pt_song_find_free_inst(&a), 10);   /* 0..9: drums, bass, keys, chop, and the four synth sounds */
    CHECK_EQ(pt_song_find_free_table(&a), 128);
    CHECK_EQ(pt_song_block_start(&a, 0, 3), 0);
    CHECK_EQ(pt_song_block_start(&a, 0, 9), 0);
    a.song[11][0] = 1; a.song[12][0] = 1;          /* row 10 stays empty: a second block */
    CHECK_EQ(pt_song_block_start(&a, 0, 12), 11);

    TEST_END("trk_song_test");
}
#else
int main(void) { return 0; }
#endif
