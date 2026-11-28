/* song.c: data model defaults, demo content, names and the save format. */
#include "song.h"
#include "pt_hal_compat.h"

/* ------------------------------------------------------------------ util */

static void zero(void *p, int n) { uint8_t *b = (uint8_t *)p; while (n-- > 0) *b++ = 0; }
static void fill(void *p, uint8_t v, int n) { uint8_t *b = (uint8_t *)p; while (n-- > 0) *b++ = v; }

static void copy_name(char *dst, const char *src, int n)
{
    int i = 0;
    while (i < n && src[i]) { dst[i] = src[i]; i++; }
    while (i < n) dst[i++] = 0;
}

uint32_t pt_crc32(const uint8_t *p, int n)
{
    uint32_t c = 0xFFFFFFFFu;
    int i, k;
    for (i = 0; i < n; i++) {
        c ^= p[i];
        for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static const char hexd[16] = {'0','1','2','3','4','5','6','7','8','9','A','B','C','D','E','F'};
void pt_hex2(uint8_t v, char out[3]) { out[0] = hexd[v >> 4]; out[1] = hexd[v & 15]; out[2] = 0; }
void pt_hex3(int v, char out[4])
{
    if (v < 0) v = 0;
    if (v > 999) v = 999;
    out[0] = (char)('0' + v / 100); out[1] = (char)('0' + (v / 10) % 10);
    out[2] = (char)('0' + v % 10); out[3] = 0;
}

/* --------------------------------------------------------------- defaults */

void pt_song_init(pt_song_t *s)
{
    int i, r;
    zero(s, sizeof *s);
    copy_name(s->name, "NEW SONG", PT_SONG_NAME_LEN);
    s->bpm = 120;
    s->transpose = 0;
    s->groove = 0;
    s->live_quantize = PT_QUANT_CHAIN_END;
    fill(s->track_vol, PT_TRACK_VOL_UNITY, PT_TRACKS);
    for (i = 0; i < PT_MK_COUNT; i++) s->master[i] = pt_master_default_byte(i);   /* the spare bytes stay 0 */
    s->track_kind[0] = PT_KIND_DRUM;
    s->track_kind[1] = PT_KIND_DRUM;
    s->track_kind[2] = PT_KIND_BASS;
    s->track_kind[3] = PT_KIND_KEYS;
    s->track_kind[4] = PT_KIND_KEYS;
    s->track_kind[5] = PT_KIND_SAMPLE;
    s->track_kind[6] = PT_KIND_SYNTH;
    s->track_kind[7] = PT_KIND_MIDI_OUT;
    fill(s->song, PT_NONE, sizeof s->song);
    for (i = 0; i < PT_CHAINS; i++) fill(s->chain[i].phrase, PT_NONE, PT_CHAIN_LEN);
    for (i = 0; i < PT_PHRASES; i++)
        for (r = 0; r < PT_STEPS; r++) {
            s->phrase[i].step[r].vel = PT_NONE;
            s->phrase[i].step[r].inst = PT_NONE;
        }
    for (i = 0; i < PT_TABLES; i++)
        for (r = 0; r < PT_TABLE_ROWS; r++) {
            s->table[i].row[r].transpose = PT_NONE;
            s->table[i].row[r].vol = PT_NONE;
        }
    for (i = 0; i < PT_GROOVES; i++) fill(s->groove_list[i].ticks, PT_NONE, PT_GROOVE_LEN);
    s->groove_list[0].ticks[0] = 6; s->groove_list[0].ticks[1] = 6;   /* straight */
    s->groove_list[1].ticks[0] = 7; s->groove_list[1].ticks[1] = 5;   /* swing */
    s->groove_list[2].ticks[0] = 8; s->groove_list[2].ticks[1] = 4;   /* hard swing */
    s->groove_list[3].ticks[0] = 4; s->groove_list[3].ticks[1] = 4;   /* triplets */
    s->groove_list[3].ticks[2] = 4;
    s->groove_list[4].ticks[0] = 3; s->groove_list[4].ticks[1] = 3;   /* double time */
    for (i = 0; i < PT_INSTRUMENTS; i++) {
        pt_instrument_t *in = &s->inst[i];
        in->kind = PT_KIND_KEYS;
        in->volume = 0x64;
        in->transp = 1;
        in->table_tic = 1;
        in->table = (uint8_t)i;
        in->used = 0;
        in->param[0] = 0xFF; in->param[1] = 0x10; in->param[2] = 0x04;
        in->param[3] = 0x50; in->param[4] = 0x64; in->param[5] = 0x28;
        in->param[13] = 0x80; in->param[15] = 0xFF;
    }
}

static void step(pt_song_t *s, int ph, int r, int midi, int vel, int inst,
                 int fx1, int v1, int fx2, int v2)
{
    pt_step_t *st = &s->phrase[ph].step[r];
    st->note = midi < 0 ? (midi == -2 ? PT_NOTE_OFF : PT_NOTE_NONE) : PT_NOTE_FROM_MIDI(midi);
    st->vel = (uint8_t)vel;
    st->inst = (uint8_t)inst;
    st->fx[0] = (uint8_t)fx1; st->fxv[0] = (uint8_t)v1;
    st->fx[1] = (uint8_t)fx2; st->fxv[1] = (uint8_t)v2;
}

static void mk_inst(pt_song_t *s, int i, const char *name, int kind, int preset)
{
    copy_name(s->inst[i].name, name, PT_NAME_LEN);
    s->inst[i].kind = (uint8_t)kind;
    s->inst[i].preset = (uint8_t)preset;
    s->inst[i].used = 1;
    if (kind == PT_KIND_DRUM) s->inst[i].transp = 0;
    pt_inst_load_defaults(&s->inst[i], i);
}

/* snd_drums.c (tune, decay, tone 0.5; level, pan, send per pad) and snd_bass.c's defaults, x 255.
 * Keep in step with those two files. */
static const uint8_t drum_level[PT_DRUM_PADS] = {0x99, 0xFF, 0xC0, 0xE6, 0xB3, 0x99, 0x80, 0x73, 0x80};
static const uint8_t drum_pan[PT_DRUM_PADS]   = {0x80, 0x80, 0x99, 0x59, 0x59, 0xB3, 0x66, 0xBF, 0x40};
static const uint8_t drum_send[PT_DRUM_PADS]  = {0x0D, 0x26, 0x4D, 0x1A, 0x26, 0x33, 0x33, 0x40, 0x4D};
static const uint8_t bass_stock[11] = {0x8C, 0x59, 0x80, 0x66, 0x00, 0x66, 0x40, 0x4D, 0xFF, 0x1A, 0x00};
/* snd_keys.c keys_defaults (table morph unison tone env cutoff res level send chorus engine) and
 * snd_sample.c sample_defaults (tune fine level pan choke loop gate decay), x 255. Until 2026-10-21
 * these two kinds had no table, so their bytes stayed 0 and were not sent (0 put the keys on the CPU) */
static const uint8_t keys_stock[11] = {0x00, 0x00, 0x4D, 0xFF, 0x59, 0xCC, 0x26, 0xE6, 0x33, 0x80, 0xFF};
static const uint8_t sample_stock[8] = {0x80, 0x80, 0xCC, 0x80, 0x80, 0x80, 0x00, 0x80};

uint8_t pt_inst_param_default(int kind, int inst, int p)
{
    int pad = (inst < 0 ? 0 : inst < 32 ? inst : 31) % PT_DRUM_PADS;   /* snd clamps the slot to its 32 first */
    if (kind == PT_KIND_DRUM) {
        if (p == 3) return drum_level[pad];
        if (p == 4) return drum_pan[pad];
        if (p == 5) return drum_send[pad];
        return 0x80;
    }
    if (kind == PT_KIND_BASS && p >= 0 && p < 11) return bass_stock[p];
    if (kind == PT_KIND_KEYS && p >= 0 && p < 11) return keys_stock[p];
    if (kind == PT_KIND_SAMPLE && p >= 0 && p < 8) return sample_stock[p];
    return 0x80;
}

/* a KEYS or SAMPLE instrument saved before those kinds had stock bytes holds zeros: give it the
 * stock values, as the engine played it then */
void pt_inst_load_defaults(pt_instrument_t *in, int inst);
static void fill_zero_insts(pt_song_t *s)
{
    int i, p, any;
    for (i = 0; i < PT_INSTRUMENTS; i++) {
        pt_instrument_t *in = &s->inst[i];
        if (!in->used || (in->kind != PT_KIND_KEYS && in->kind != PT_KIND_SAMPLE)) continue;
        for (any = 0, p = 0; p < PT_INST_PARAMS; p++) any |= in->param[p];
        if (!any) pt_inst_load_defaults(in, i);
    }
}

void pt_inst_load_defaults(pt_instrument_t *in, int inst)
{
    int p;
    if (in->kind == PT_KIND_SYNTH || in->kind == PT_KIND_MIDI_OUT) return;   /* synths carry their own bytes */
    for (p = 0; p < PT_INST_PARAMS; p++) in->param[p] = pt_inst_param_default(in->kind, inst, p);
}

const char *pt_drum_pad_name(int pad)
{
    static const char *n[PT_DRUM_PADS] = {"KICK", "SNARE", "CLAP", "HAT", "OPEN", "TOM", "RIM", "PERC", "CRASH"};
    return n[((pad % PT_DRUM_PADS) + PT_DRUM_PADS) % PT_DRUM_PADS];
}

int pt_drum_pad_note(int pad)
{
    static const uint8_t n[PT_DRUM_PADS] = {36, 38, 39, 42, 46, 45, 37, 56, 49};
    return n[((pad % PT_DRUM_PADS) + PT_DRUM_PADS) % PT_DRUM_PADS];
}

/* note helpers for the demo */
static void hit(pt_song_t *s, int ph, int r, int midi, int vel, int inst) { step(s, ph, r, midi, vel, inst, 0, 0, 0, 0); }
static void off(pt_song_t *s, int ph, int r) { step(s, ph, r, -2, PT_NONE, PT_NONE, 0, 0, 0, 0); }
static void chain4(pt_song_t *s, int c, int p0, int p1, int p2, int p3, int t0, int t1, int t2, int t3)
{
    s->chain[c].phrase[0] = (uint8_t)p0; s->chain[c].phrase[1] = (uint8_t)p1;
    s->chain[c].phrase[2] = (uint8_t)p2; s->chain[c].phrase[3] = (uint8_t)p3;
    s->chain[c].transpose[0] = (int8_t)t0; s->chain[c].transpose[1] = (int8_t)t1;
    s->chain[c].transpose[2] = (int8_t)t2; s->chain[c].transpose[3] = (int8_t)t3;
}

/*
 * The demo: "POCKET HOUSE", a 128 BPM house track in A minor (Am F C G, one bar each) that plays
 * start to finish and stops: intro, build with a snare roll, drop, second drop, breakdown, build,
 * drop, outro. Every chain is four bars, so every song row is four bars on every track; a track
 * that rests plays the silent chain 0E, because an empty song cell would send it back to the top
 * of its block. The last row's chains end with HOP FF, which stops each track.
 *
 *   T1 kick (four on the floor)   T2 clap and snare   T3 Moog bass    T4 keys arpeggios
 *   T5 hats                       T6 crash and the snare roll         T7 lead   T8 pad
 *
 * A drum instrument plays the pad of its slot number mod 9 (kick, snare, clap, hat, open hat,
 * tom, rim, perc, crash), so the clap is instrument 11 (pad 2), the open hat 13 (pad 4) and the
 * crash 17 (pad 8); 0..9 are the kick, snare, bass, hat, keys, chop and the four synth sounds.
 */
/* The demo's sounds: a fresh song, "POCKET HOUSE" at 128 BPM, the track groups, the instruments
 * with their knob bytes and volumes. pt_song_mixcheck starts from the same call, so the two
 * built in songs agree note for note on what a sound is. */
static void demo_sounds(pt_song_t *s)
{
    int i;
    pt_song_init(s);
    copy_name(s->name, "POCKET HOUSE", PT_SONG_NAME_LEN);
    s->bpm = 128;
    s->track_kind[0] = PT_KIND_DRUM;  s->track_kind[1] = PT_KIND_DRUM;
    s->track_kind[2] = PT_KIND_BASS;  s->track_kind[3] = PT_KIND_KEYS;
    s->track_kind[4] = PT_KIND_DRUM;  s->track_kind[5] = PT_KIND_DRUM;
    s->track_kind[6] = PT_KIND_SYNTH; s->track_kind[7] = PT_KIND_SYNTH;

    mk_inst(s, 0, "KICK", PT_KIND_DRUM, 0);
    mk_inst(s, 1, "SNARE", PT_KIND_DRUM, 1);
    mk_inst(s, 2, "SUBBASS", PT_KIND_BASS, 0);
    mk_inst(s, 3, "HAT", PT_KIND_DRUM, 3);
    mk_inst(s, 4, "EPIANO", PT_KIND_KEYS, 0);
    mk_inst(s, 5, "CHOP", PT_KIND_SAMPLE, 0);
    mk_inst(s, 6, "LEAD", PT_KIND_SYNTH, 0);
    mk_inst(s, 11, "CLAP", PT_KIND_DRUM, 2);
    mk_inst(s, 13, "OPENHAT", PT_KIND_DRUM, 4);
    mk_inst(s, 17, "CRASH", PT_KIND_DRUM, 8);
    {
        /* the four synth sounds side by side, so B+LEFT/RIGHT on the panel flips through them
         * (bytes = knob x 255; times: 1 ms x e^(9.6 x knob)) */
        static const uint8_t lead[PT_INST_PARAMS] = {     /* three detuned saws over a pulse an octave down,
                                                             a slower attack and a gentle filter (2026-10-21:
                                                             the thin saw pluck read as a toy on the Pocket) */
            0x00, 0x00, 0x40, 0x66, 0x26, 0x00, 0x33, 0x00,
            0x00, 0x99, 0x33, 0x8C, 0x1A, 0xA6, 0xB2, 0xA6};   /* attack 0x33 -> 0x1A: the soft start read as an e-piano */
        static const uint8_t pad[PT_INST_PARAMS] = {      /* 7 detuned saws, 0.6 s swell, 1.5 s tail */
            0x00, 0x00, 0xB3, 0x80, 0x00, 0xCA, 0x80, 0x66,
            0x08, 0x99, 0x26, 0x8C, 0xAB, 0xB8, 0xD9, 0xC2};   /* osc 2 a fifth up, the sub an octave down: a power chord per note (Ryan, 2026-10-21) */
        static const uint8_t pluck[PT_INST_PARAMS] = {    /* bright, octave up, no sustain */
            0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x4C, 0x00,
            0x00, 0x59, 0x66, 0xCC, 0x00, 0x73, 0x00, 0x73};
        static const uint8_t sbass[PT_INST_PARAMS] = {    /* saw plus an octave down and the sub */
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x80,
            0x00, 0x59, 0x59, 0xB3, 0x00, 0x80, 0x80, 0x59};
        mk_inst(s, 7, "PAD", PT_KIND_SYNTH, 0);
        mk_inst(s, 8, "PLUCK", PT_KIND_SYNTH, 0);
        mk_inst(s, 9, "SYNBASS", PT_KIND_SYNTH, 0);
        for (i = 0; i < PT_INST_PARAMS; i++) {
            s->inst[6].param[i] = lead[i];
            s->inst[7].param[i] = pad[i];
            s->inst[8].param[i] = pluck[i];
            s->inst[9].param[i] = sbass[i];
        }
    }
    /* Levels, measured on the Mac stems (scratchpad lufs.py, drop section, 2026-10-21): at the
     * stock 0x64 the lead sat at -24 LUFS against the kick's -24 and the pad at -26, over the clap
     * and 6 dB over the bass, so the drums vanished when the synths came in. Lead -7 dB, pad
     * -6.5 dB, keys -2 dB, bass to the top of its range (+2 dB; its engine gain carries the rest). */
    /* +4 dB on the chip voices (2026-10-21 mix pass): the CPU bus runs hotter into the glue and
     * the trim is up, and they are mixed in hardware after both */
    s->inst[6].volume = 0x40;   /* LEAD */
    s->inst[7].volume = 0x4D;   /* PAD */
    s->inst[4].volume = 0x42;   /* EPIANO: 0x7F (clamped to unity) until the keys became a 16th note arpeggio, which retriggers every step: 0x42 keeps their drop loudness (-27.5 LUFS stem; 2026-10-21) */
    s->inst[4].param[5] = 0xFF; /* EPIANO cutoff open: its stem was 99% low mids */
    s->inst[11].param[2] = 0xB3;/* CLAP tone up for presence */
    s->inst[3].param[5] = 0x59; /* HAT send up: the stereo plate gives the top some width */
    s->inst[13].param[5] = 0x59;/* OPENHAT too */
    s->inst[2].volume = 0x7F;   /* SUBBASS */
    /* SUBBASS voiced like a Moog: darker cutoff with a bigger envelope, longer decay, the sub
     * oscillator up, the ladder driven hard (knobs: cutoff res env decay glide sub wave drive) */
    s->inst[2].param[0] = 0x73; s->inst[2].param[1] = 0x66; s->inst[2].param[2] = 0x8C; s->inst[2].param[3] = 0x99;
    s->inst[2].param[5] = 0xCC; s->inst[2].param[7] = 0x80; s->inst[2].param[8] = 0xBD;   /* sub 0.8, drive 0.5, level 0.74: -24 LUFS in the drop, the kick -23.6 */
}

/* The demo's material: the phrases and the chains 01..0F both built in songs arrange. */
static void demo_material(pt_song_t *s)
{
    int r, i;
    static const int prog[4] = { 0, -4, 3, -2 };      /* Am F C G as transposes of A */

    /* ---- phrases ---- */
    for (r = 0; r < 16; r += 4) hit(s, 0x01, r, 36, 0x7F, 0);              /* 01 kick on every beat */
    for (r = 0; r < 16; r += 4) hit(s, 0x03, r, 36, 0x7F, 0);              /* 03 the last kick bar: stop */
    step(s, 0x03, 15, -1, PT_NONE, PT_NONE, PT_FX_HOP, 0xFF, 0, 0);
    hit(s, 0x10, 4, 39, 0x70, 11); hit(s, 0x10, 12, 39, 0x70, 11);         /* 10 clap on 2 and 4 */
    hit(s, 0x11, 4, 39, 0x70, 11); hit(s, 0x11, 12, 39, 0x70, 11);         /* 11 the same with a snare fill */
    hit(s, 0x11, 14, 38, 0x48, 1); hit(s, 0x11, 15, 38, 0x58, 1);
    for (r = 0; r < 16; r += 4) hit(s, 0x12, r, 38, 0x38, 1);              /* 12..15 the snare roll: quarters, */
    for (r = 0; r < 16; r += 2) hit(s, 0x13, r, 38, 0x48, 1);              /* eighths, sixteenths, then */
    for (r = 0; r < 16; r++) hit(s, 0x14, r, 38, 0x50 + r, 1);              /* thirty seconds rising */
    for (r = 0; r < 16; r++) step(s, 0x15, r, 38, 0x60 + r, 1, PT_FX_RET, 0x03, 0, 0);
    hit(s, 0x16, 0, 49, 0x60, 17);                                          /* 16 a crash on the one */
    for (r = 0; r < 16; r++) {                                              /* 20 hats: closed 16ths, open offbeats */
        if ((r & 3) == 2) hit(s, 0x20, r, 46, 0x58, 13);
        else hit(s, 0x20, r, 42, (r & 1) ? 0x22 : 0x34, 3);
    }
    for (r = 2; r < 16; r += 4) hit(s, 0x21, r, 46, 0x48, 13);             /* 21 just the open offbeats */
    for (r = 2; r < 16; r += 4) hit(s, 0x22, r, 46, 0x48, 13);             /* 22 the same, then stop */
    step(s, 0x22, 15, -1, PT_NONE, PT_NONE, PT_FX_HOP, 0xFF, 0, 0);
    /* 30 the bass: offbeat A2 with a ghost and an octave pop; each note holds two steps and ends
     * on the kick (the house sidechain shape: one step read as tame, three fought the kick under
     * the limiter) */
    hit(s, 0x30, 2, 45, 0x70, 2);  off(s, 0x30, 4);
    hit(s, 0x30, 6, 45, 0x70, 2);  off(s, 0x30, 8);
    hit(s, 0x30, 10, 45, 0x70, 2); off(s, 0x30, 12);
    hit(s, 0x30, 13, 45, 0x40, 2);
    hit(s, 0x30, 14, 57, 0x60, 2); off(s, 0x30, 15);
    /* 40..43 keys: the chord written out as a 16th note arpeggio (root, third, fifth, twice) on the
     * one and the three of each bar, minor on Am, major on F C G, the first note of each run
     * accented. It was an ARP command on a held note, which cycles at the sequencer's tick (about
     * 50 notes a second): a 120 ms chiptune trill at the start of every stab that Ryan heard as
     * a weird trill through the build and the drops (2026-10-21) */
    {
        static const int root[4] = { 69, 65, 72, 67 }, third[4] = { 3, 4, 4, 4 };   /* an octave up (2026-10-21 mix pass): the stabs sit in the mids, not the low mids */
        for (i = 0; i < 4; i++) {
            const int run[6] = { 0, third[i], 7, 0, third[i], 7 };
            for (r = 0; r < 6; r++) {
                hit(s, 0x40 + i, r, root[i] + run[r], r ? 0x50 : 0x5C, 4);
                hit(s, 0x40 + i, 8 + r, root[i] + run[r], r ? 0x44 : 0x4C, 4);
            }
            off(s, 0x40 + i, 6); off(s, 0x40 + i, 14);
        }
    }
    hit(s, 0x50, 0, 69, 0x60, 7); off(s, 0x50, 15);                          /* 50 the pad, a bar per chord (an octave up since the mix pass) */
    hit(s, 0x51, 0, 69, 0x60, 7); step(s, 0x51, 15, -2, PT_NONE, PT_NONE, PT_FX_HOP, 0xFF, 0, 0);
    /* 60..63 the lead hook, A minor pentatonic over Am F C G */
    {
        static const int8_t hook[4][7] = {
            { 76, 72, 69, 76, 74, 72, 69 },
            { 72, 69, 65, 69, 72, 69, 67 },
            { 76, 79, 76, 74, 72, 74, 76 },
            { 74, 71, 67, 71, 74, 71, 74 } };
        static const int8_t at[7] = { 0, 3, 6, 8, 10, 12, 14 };
        for (i = 0; i < 4; i++) {
            for (r = 0; r < 7; r++) hit(s, 0x60 + i, at[r], hook[i][r], r ? 0x60 : 0x70, r ? PT_NONE : 6);
            off(s, 0x60 + i, 15);
        }
    }
    /* 70 silent (rests), 71 silent then stop */
    step(s, 0x70, 0, -1, PT_NONE, PT_NONE, 0, 0, 0, 0);
    step(s, 0x71, 15, -1, PT_NONE, PT_NONE, PT_FX_HOP, 0xFF, 0, 0);

    /* ---- chains, four bars each ---- */
    chain4(s, 0x01, 0x01, 0x01, 0x01, 0x01, 0, 0, 0, 0);      /* kick */
    chain4(s, 0x02, 0x01, 0x01, 0x01, 0x03, 0, 0, 0, 0);      /* kick, ends */
    chain4(s, 0x03, 0x10, 0x10, 0x10, 0x11, 0, 0, 0, 0);      /* claps with a fill */
    chain4(s, 0x04, 0x12, 0x13, 0x14, 0x15, 0, 0, 0, 0);      /* snare roll build */
    chain4(s, 0x05, 0x16, 0x70, 0x70, 0x70, 0, 0, 0, 0);      /* crash on the downbeat */
    chain4(s, 0x06, 0x20, 0x20, 0x20, 0x20, 0, 0, 0, 0);      /* full hats */
    chain4(s, 0x07, 0x21, 0x21, 0x21, 0x21, 0, 0, 0, 0);      /* light hats */
    chain4(s, 0x08, 0x30, 0x30, 0x30, 0x30, prog[0], prog[1], prog[2], prog[3]);   /* bass */
    chain4(s, 0x09, 0x40, 0x41, 0x42, 0x43, 0, 0, 0, 0);      /* keys */
    chain4(s, 0x0A, 0x50, 0x50, 0x50, 0x50, prog[0], prog[1], prog[2], prog[3]);   /* pad */
    chain4(s, 0x0B, 0x60, 0x61, 0x62, 0x63, 0, 0, 0, 0);      /* lead */
    chain4(s, 0x0C, 0x50, 0x50, 0x50, 0x51, prog[0], prog[1], prog[2], prog[3]);   /* pad, ends */
    chain4(s, 0x0D, 0x21, 0x21, 0x21, 0x22, 0, 0, 0, 0);      /* light hats, end */
    chain4(s, 0x0E, 0x70, 0x70, 0x70, 0x70, 0, 0, 0, 0);      /* four bars of rest */
    chain4(s, 0x0F, 0x70, 0x70, 0x70, 0x71, 0, 0, 0, 0);      /* rest, then stop */
}

void pt_song_demo(pt_song_t *s)
{
    int r, i;
    demo_sounds(s);
    demo_material(s);

    /* ---- the song: ten rows of four bars ---- */
    {
        static const uint8_t rows[10][PT_TRACKS] = {
            /*            kick  clap  bass  keys  hats  fx    lead  pad  */
            /* 00 intro */ { 0x01, 0x0E, 0x0E, 0x0E, 0x07, 0x05, 0x0E, 0x0A },
            /* 01 intro */ { 0x01, 0x0E, 0x08, 0x0E, 0x07, 0x0E, 0x0E, 0x0A },
            /* 02 build */ { 0x01, 0x0E, 0x08, 0x09, 0x06, 0x04, 0x0E, 0x0A },
            /* 03 drop  */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x05, 0x0B, 0x0A },
            /* 04 drop  */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0A },
            /* 05 break */ { 0x0E, 0x0E, 0x0E, 0x09, 0x0E, 0x05, 0x0B, 0x0A },
            /* 06 build */ { 0x01, 0x0E, 0x08, 0x09, 0x07, 0x04, 0x0E, 0x0A },
            /* 07 drop  */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x05, 0x0B, 0x0A },
            /* 08 drop  */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0A },
            /* 09 outro */ { 0x02, 0x0F, 0x0F, 0x0F, 0x0D, 0x0F, 0x0F, 0x0C } };
        for (r = 0; r < 10; r++)
            for (i = 0; i < PT_TRACKS; i++) s->song[r][i] = rows[r][i];
    }

    /* scenes: jump points for a live set */
    {
        static const char *names[6] = { "INTRO", "BUILD", "DROP", "BREAK", "DROP 2", "OUTRO" };
        static const uint8_t at_row[6] = { 0, 2, 3, 5, 7, 9 };
        for (i = 0; i < 6; i++) {
            copy_name(s->scene[i].name, names[i], PT_NAME_LEN);
            s->scene[i].song_row = at_row[i]; s->scene[i].used = 1;
        }
        s->scene[3].fx_latch = 1u << PT_FX_REVERB_WASH;      /* the breakdown keeps a wash on */
    }
}

/*
 * MIX CHECK: the demo's sounds and chains, arranged so each one can be judged on its own and as
 * it joins the others (2026-10-21). 23 rows of four bars (7.5 s each at 128 BPM, 172.5 s in all):
 * the kick alone for two rows, then the bass, hats, clap, keys, lead and pad join two rows at a
 * time, two rows of everything (a crash on the first), then each sound alone for one row. The
 * last row's chains end with HOP FF, so the song stops by itself. Fifteen scenes jump to each
 * stage. The host renders it with PT_SONG=mixcheck; PROJECT's DEMO row loads it on the Pocket.
 */
void pt_song_mixcheck(pt_song_t *s)
{
    int r, i;
    demo_sounds(s);
    copy_name(s->name, "MIX CHECK", PT_SONG_NAME_LEN);
    demo_material(s);
    {
        static const uint8_t rows[23][PT_TRACKS] = {
            /*                 kick  clap  bass  keys  hats  fx    lead  pad  */
            /* 00 kick      */ { 0x01, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 01           */ { 0x01, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 02 +bass     */ { 0x01, 0x0E, 0x08, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 03           */ { 0x01, 0x0E, 0x08, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 04 +hats     */ { 0x01, 0x0E, 0x08, 0x0E, 0x06, 0x0E, 0x0E, 0x0E },
            /* 05           */ { 0x01, 0x0E, 0x08, 0x0E, 0x06, 0x0E, 0x0E, 0x0E },
            /* 06 +clap     */ { 0x01, 0x03, 0x08, 0x0E, 0x06, 0x0E, 0x0E, 0x0E },
            /* 07           */ { 0x01, 0x03, 0x08, 0x0E, 0x06, 0x0E, 0x0E, 0x0E },
            /* 08 +keys     */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0E, 0x0E },
            /* 09           */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0E, 0x0E },
            /* 10 +lead     */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0E },
            /* 11           */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0E },
            /* 12 +pad      */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0A },
            /* 13           */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0A },
            /* 14 all       */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x05, 0x0B, 0x0A },
            /* 15           */ { 0x01, 0x03, 0x08, 0x09, 0x06, 0x0E, 0x0B, 0x0A },
            /* 16 kick      */ { 0x01, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 17 bass      */ { 0x0E, 0x0E, 0x08, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 18 hats      */ { 0x0E, 0x0E, 0x0E, 0x0E, 0x06, 0x0E, 0x0E, 0x0E },
            /* 19 clap      */ { 0x0E, 0x03, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 20 keys      */ { 0x0E, 0x0E, 0x0E, 0x09, 0x0E, 0x0E, 0x0E, 0x0E },
            /* 21 lead      */ { 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0E, 0x0B, 0x0E },
            /* 22 pad, end  */ { 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0F, 0x0C } };
        for (r = 0; r < 23; r++)
            for (i = 0; i < PT_TRACKS; i++) s->song[r][i] = rows[r][i];
    }
    {
        static const char *names[15] = { "KICK", "+BASS", "+HATS", "+CLAP", "+KEYS", "+LEAD", "+PAD", "ALL",
                                         "KICK ALONE", "BASS ALONE", "HATS ALONE", "CLAP ALONE", "KEYS ALONE",
                                         "LEAD ALONE", "PAD ALONE" };
        static const uint8_t at_row[15] = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 17, 18, 19, 20, 21, 22 };
        for (i = 0; i < 15; i++) {
            copy_name(s->scene[i].name, names[i], PT_NAME_LEN);
            s->scene[i].song_row = at_row[i]; s->scene[i].used = 1;
        }
    }
}

/* ------------------------------------------------------------- queries */

int pt_song_chain_empty(const pt_song_t *s, int chain)
{
    int i;
    if (chain < 0 || chain >= PT_CHAINS) return 1;
    for (i = 0; i < PT_CHAIN_LEN; i++) if (s->chain[chain].phrase[i] != PT_NONE) return 0;
    return 1;
}

int pt_song_phrase_empty(const pt_song_t *s, int phrase)
{
    int i, c;
    const pt_phrase_t *p;
    if (phrase < 0 || phrase >= PT_PHRASES) return 1;
    p = &s->phrase[phrase];
    for (i = 0; i < PT_STEPS; i++) {
        if (p->step[i].note != PT_NOTE_NONE || p->step[i].inst != PT_NONE ||
            p->step[i].vel != PT_NONE) return 0;
        for (c = 0; c < PT_FX_COLS; c++) if (p->step[i].fx[c]) return 0;
    }
    return 1;
}

int pt_song_chain_used(const pt_song_t *s, int chain)
{
    int r, t, n = 0;
    for (r = 0; r < PT_SONG_ROWS; r++)
        for (t = 0; t < PT_TRACKS; t++)
            if (s->song[r][t] == chain) n++;
    return n;
}

int pt_song_phrase_used(const pt_song_t *s, int phrase)
{
    int c, i, n = 0;
    for (c = 0; c < PT_CHAINS; c++)
        for (i = 0; i < PT_CHAIN_LEN; i++)
            if (s->chain[c].phrase[i] == phrase) n++;
    return n;
}

int pt_song_find_free_chain(const pt_song_t *s)
{
    int c;
    for (c = 1; c < PT_CHAINS; c++)
        if (pt_song_chain_empty(s, c) && !pt_song_chain_used(s, c)) return c;
    return -1;
}

int pt_song_find_free_phrase(const pt_song_t *s)
{
    int p;
    for (p = 1; p < PT_PHRASES; p++)
        if (pt_song_phrase_empty(s, p) && !pt_song_phrase_used(s, p)) return p;
    return -1;
}

int pt_song_find_free_inst(const pt_song_t *s)
{
    int i;
    for (i = 0; i < PT_INSTRUMENTS; i++) if (!s->inst[i].used) return i;
    return -1;
}

int pt_song_find_free_table(const pt_song_t *s)
{
    int t, r, c;
    for (t = PT_INSTRUMENTS; t < PT_TABLES; t++) {
        int empty = 1;
        for (r = 0; r < PT_TABLE_ROWS && empty; r++) {
            const pt_table_row_t *row = &s->table[t].row[r];
            if (row->transpose != PT_NONE || row->vol != PT_NONE) empty = 0;
            for (c = 0; c < PT_FX_COLS; c++) if (row->fx[c]) empty = 0;
        }
        if (empty) return t;
    }
    return -1;
}

int pt_song_block_start(const pt_song_t *s, int track, int row)
{
    if (row < 0) row = 0;
    if (row >= PT_SONG_ROWS) row = PT_SONG_ROWS - 1;
    while (row > 0 && s->song[row - 1][track] != PT_NONE) row--;
    return row;
}

/* ------------------------------------------------------------------ names */

void pt_note_name(uint8_t note, char out[4])
{
    static const char names[12][2] = {
        {'C','-'},{'C','#'},{'D','-'},{'D','#'},{'E','-'},{'F','-'},
        {'F','#'},{'G','-'},{'G','#'},{'A','-'},{'A','#'},{'B','-'}};
    if (note == PT_NOTE_NONE) { out[0] = out[1] = out[2] = '-'; }
    else if (note == PT_NOTE_OFF) { out[0] = 'O'; out[1] = 'F'; out[2] = 'F'; }
    else {
        int m = PT_NOTE_TO_MIDI(note);
        int oct = m / 12 - 1; /* MIDI 60 = C-4 */
        out[0] = names[m % 12][0];
        out[1] = names[m % 12][1];
        out[2] = (char)(oct < 0 ? '<' : (oct > 9 ? '>' : '0' + oct));
    }
    out[3] = 0;
}

typedef struct { const char name[4]; uint8_t impl; const char *help; } fxdef_t;

static const fxdef_t fxdefs[PT_FX_COUNT_BASE] = {
    {"---", 1, "NO COMMAND"},
    {"ARP", 1, "ARPEGGIO +X +Y SEMITONES"},
    {"ARC", 1, "ARP CONFIG: X MODE, Y SPEED IN TICKS"},
    {"CHA", 1, "CHANCE: X LEFT SIDE, Y RIGHT SIDE (0 NEVER, F ALWAYS)"},
    {"DEL", 1, "DELAY THIS ROW BY XX TICKS"},
    {"GRV", 1, "GROOVE XX FOR THIS TRACK"},
    {"GGR", 1, "GROOVE XX FOR ALL TRACKS"},
    {"HOP", 1, "HOP TO ROW Y OF NEXT PHRASE. FF STOPS TRACK"},
    {"INS", 1, "SET INSTRUMENT XX"},
    {"KIL", 1, "KILL NOTE AFTER XX TICKS"},
    {"OFF", 1, "NOTE OFF (RELEASE) AFTER XX TICKS"},
    {"RET", 1, "RETRIG: Y TICKS, X VOLUME RAMP (0-7 DOWN, 8-F UP)"},
    {"REP", 1, "REPEAT LAST FX, ADD XX EACH STEP. 00 STOPS"},
    {"RTO", 1, "REPEAT TO: STOP REP AT XX"},
    {"RND", 1, "RANDOMIZE LAST FX: X LEFT, Y RIGHT RANGE"},
    {"PSL", 1, "PORTAMENTO TO NOTE OVER XX TICKS"},
    {"PBN", 1, "PITCH BEND: 00-7F UP, 80-FF DOWN PER TICK"},
    {"PVB", 1, "VIBRATO: X SPEED, Y DEPTH"},
    {"PVX", 1, "EXTREME VIBRATO: X SPEED, Y DEPTH"},
    {"SNG", 1, "SONG HOP: THIS TRACK +XX SONG ROWS (SIGNED)"},
    {"NTH", 1, "NTH LOOP: SKIP LEFT (X) OR RIGHT (Y) UNLESS LOOP MATCHES"},
    {"TBL", 1, "TABLE XX FOR THIS INSTRUMENT"},
    {"THO", 1, "TABLE HOP TO ROW 0X"},
    {"TIC", 1, "TABLE TICK RATE XX (00 = ON TRIGGER)"},
    {"TBX", 1, "AUX TABLE XX ON THIS TRACK, 00 STOPS"},
    {"TPO", 1, "TEMPO XX BPM (HEX). 00 KEEPS"},
    {"TSP", 1, "GLOBAL SONG TRANSPOSE XX (SIGNED)"},
    {"VOL", 1, "VOLUME OFFSET XX (SIGNED, RELATIVE)"},
    {"PIT", 1, "PITCH OFFSET XX SEMITONES (SIGNED)"},
    {"FIN", 1, "FINE TUNE XX: -1 TO +1 SEMITONE"},
    {"VT1", 1, "TRACK 1 VOLUME XX"},
    {"VT2", 1, "TRACK 2 VOLUME XX"},
    {"VT3", 1, "TRACK 3 VOLUME XX"},
    {"VT4", 1, "TRACK 4 VOLUME XX"},
    {"VT5", 1, "TRACK 5 VOLUME XX"},
    {"VT6", 1, "TRACK 6 VOLUME XX"},
    {"VT7", 1, "TRACK 7 VOLUME XX"},
    {"VT8", 1, "TRACK 8 VOLUME XX"},
    {"RNL", 0, "RANDOMIZE LEFT COMMAND (NOT YET)"},
    {"RMX", 0, "REMIX TRACKS TO THE LEFT (NOT YET)"},
    {"SCA", 0, "TRACK SCALE (NOT YET)"},
    {"SCG", 0, "GLOBAL SCALE (NOT YET)"},
    {"SED", 0, "RANDOM SEED (NOT YET)"},
    {"NXT", 0, "TRIGGER INSTRUMENT ON NEXT TRACK (NOT YET)"},
    {"VMV", 0, "MAIN VOLUME (NOT YET)"},
    {"EQM", 0, "MIX EQ (NOT YET)"},
    {"EQI", 0, "INSTRUMENT EQ (NOT YET)"},
};

void pt_fx_name(uint8_t fx, int kind, char out[4])
{
    const char *n;
    if (fx < PT_FX_COUNT_BASE) n = fxdefs[fx].name;
    else if (fx >= PT_FX_PARAM0 && fx <= PT_FX_PARAM15) n = pt_param_name(kind, fx - PT_FX_PARAM0);
    else n = "???";
    out[0] = n[0]; out[1] = n[1]; out[2] = n[2]; out[3] = 0;
}

const char *pt_fx_help(uint8_t fx)
{
    if (fx < PT_FX_COUNT_BASE) return fxdefs[fx].help;
    if (fx >= PT_FX_PARAM0 && fx <= PT_FX_PARAM15) return "SET INSTRUMENT PARAMETER XX (ABSOLUTE)";
    return "UNKNOWN COMMAND";
}

int pt_fx_implemented(uint8_t fx)
{
    if (fx < PT_FX_COUNT_BASE) return fxdefs[fx].impl;
    return fx >= PT_FX_PARAM0 && fx <= PT_FX_PARAM15;
}

uint8_t pt_fx_step(uint8_t fx, int dir)
{
    if (dir > 0) {
        if (fx == PT_FX_COUNT_BASE - 1) return PT_FX_PARAM0;
        if (fx >= PT_FX_PARAM15) return PT_FX_PARAM15;
        return (uint8_t)(fx + 1);
    }
    if (fx == PT_FX_PARAM0) return PT_FX_COUNT_BASE - 1;
    if (fx == 0) return 0;
    if (fx > PT_FX_PARAM15) return PT_FX_PARAM15;
    return (uint8_t)(fx - 1);
}

const char *pt_kind_name(int kind)
{
    static const char *n[PT_KIND_COUNT] = {"DRUM", "BASS", "KEYS", "SAMPLE", "SYNTH", "MIDI OUT"};
    return (kind >= 0 && kind < PT_KIND_COUNT) ? n[kind] : "NONE";
}

const char *pt_kind_short(int kind)
{
    static const char *n[PT_KIND_COUNT] = {"DRM", "BAS", "KEY", "SMP", "SYN", "MID"};
    return (kind >= 0 && kind < PT_KIND_COUNT) ? n[kind] : "---";
}

/* The sound engines' knobs come from the shared table in track_kinds.h (one table for trk/ and
 * snd/, checked against the engines by run_snd.sh); MIDI OUT has no engine, its labels live here. */
const char *pt_param_name(int kind, int p)
{
    static const char *midi[PT_INST_PARAMS] = {
        "CCA", "CCB", "CCC", "CCD", "CCE", "CCF", "CCG", "CCH",
        "PRG", "BNK", "VEL", "LEN", "CHN", "TRN", "CLK", "PCH"};
    if (p < 0 || p >= PT_INST_PARAMS) return "???";
    if (kind == PT_KIND_MIDI_OUT) return midi[p];
    return pt_param_label(kind, p);
}

/* ------------------------------------------------------------ serialiser */

typedef struct { uint8_t *p; int cap, n, err; } wr_t;
typedef struct { const uint8_t *p; int len, n, err; } rd_t;

static void w8(wr_t *w, uint32_t v) { if (w->n < w->cap) w->p[w->n] = (uint8_t)v; else w->err = 1; w->n++; }
static void w16(wr_t *w, uint32_t v) { w8(w, v & 0xFF); w8(w, v >> 8); }
static void w32(wr_t *w, uint32_t v) { w16(w, v & 0xFFFF); w16(w, v >> 16); }
static void wbytes(wr_t *w, const void *src, int n) { const uint8_t *b = (const uint8_t *)src; while (n-- > 0) w8(w, *b++); }

static uint32_t r8(rd_t *r) { if (r->n < r->len) return r->p[r->n++]; r->err = 1; r->n++; return 0; }
static uint32_t r16(rd_t *r) { uint32_t lo = r8(r); return lo | (r8(r) << 8); }
static uint32_t r32(rd_t *r) { uint32_t lo = r16(r); return lo | (r16(r) << 16); }
static void rbytes(rd_t *r, void *dst, int n) { uint8_t *b = (uint8_t *)dst; while (n-- > 0) *b++ = (uint8_t)r8(r); }

#define PT_HDR_BYTES 16 /* magic u32, version u16, flags u16, payload u32, crc u32 */

static void write_payload(wr_t *w, const pt_song_t *s)
{
    int i, r, c;
    wbytes(w, s->name, PT_SONG_NAME_LEN);
    w16(w, s->bpm);
    w8(w, (uint8_t)s->transpose);
    w8(w, s->groove);
    w8(w, s->live_quantize);
    wbytes(w, s->track_kind, PT_TRACKS);
    wbytes(w, s->song, PT_SONG_ROWS * PT_TRACKS);
    for (i = 0; i < PT_CHAINS; i++) {
        wbytes(w, s->chain[i].phrase, PT_CHAIN_LEN);
        wbytes(w, s->chain[i].transpose, PT_CHAIN_LEN);
    }
    for (i = 0; i < PT_PHRASES; i++)
        for (r = 0; r < PT_STEPS; r++) {
            const pt_step_t *st = &s->phrase[i].step[r];
            w8(w, st->note); w8(w, st->vel); w8(w, st->inst);
            for (c = 0; c < PT_FX_COLS; c++) { w8(w, st->fx[c]); w8(w, st->fxv[c]); }
        }
    for (i = 0; i < PT_TABLES; i++)
        for (r = 0; r < PT_TABLE_ROWS; r++) {
            const pt_table_row_t *row = &s->table[i].row[r];
            w8(w, row->transpose); w8(w, row->vol);
            for (c = 0; c < PT_FX_COLS; c++) { w8(w, row->fx[c]); w8(w, row->fxv[c]); }
        }
    for (i = 0; i < PT_GROOVES; i++) wbytes(w, s->groove_list[i].ticks, PT_GROOVE_LEN);
    for (i = 0; i < PT_INSTRUMENTS; i++) {
        const pt_instrument_t *in = &s->inst[i];
        wbytes(w, in->name, PT_NAME_LEN);
        w8(w, in->kind); w8(w, in->preset); w8(w, in->midi_ch); w8(w, in->volume);
        w8(w, in->transp); w8(w, in->table_tic); w8(w, in->table); w8(w, in->used);
        wbytes(w, in->param, PT_INST_PARAMS);
    }
    for (i = 0; i < PT_SCENES; i++) {
        wbytes(w, s->scene[i].name, PT_NAME_LEN);
        w8(w, s->scene[i].song_row); w8(w, s->scene[i].mute_mask);
        w8(w, s->scene[i].fx_latch); w8(w, s->scene[i].used);
    }
    wbytes(w, s->track_vol, PT_TRACKS);   /* version 3 */
    wbytes(w, s->master, PT_MASTER_KNOBS); /* version 4 */
}

int pt_song_save(const pt_song_t *s, uint8_t *buf, int cap)
{
    wr_t w;
    int payload;
    if (!buf || cap < PT_HDR_BYTES) return -1;
    w.p = buf; w.cap = cap; w.n = PT_HDR_BYTES; w.err = 0;
    write_payload(&w, s);
    if (w.err) return -2;
    payload = w.n - PT_HDR_BYTES;
    w.n = 0;
    w32(&w, PT_SONG_MAGIC);
    w16(&w, PT_SONG_FORMAT_VERSION);
    w16(&w, 0);
    w32(&w, (uint32_t)payload);
    w32(&w, pt_crc32(buf + PT_HDR_BYTES, payload));
    return PT_HDR_BYTES + payload;
}

int pt_song_load(pt_song_t *s, const uint8_t *buf, int len)
{
    rd_t r;
    uint32_t payload, crc;
    int i, k, c, version;
    if (!buf || len < PT_HDR_BYTES) return -1;
    r.p = buf; r.len = len; r.n = 0; r.err = 0;
    if (r32(&r) != PT_SONG_MAGIC) return -2;
    version = (int)r16(&r);
    if (version < 2 || version > PT_SONG_FORMAT_VERSION) return -3;
    (void)r16(&r);
    payload = r32(&r);
    crc = r32(&r);
    if ((int)payload > len - PT_HDR_BYTES) return -4;
    if (pt_crc32(buf + PT_HDR_BYTES, (int)payload) != crc) return -5;
    r.len = PT_HDR_BYTES + (int)payload;

    rbytes(&r, s->name, PT_SONG_NAME_LEN);
    s->bpm = (uint16_t)r16(&r);
    s->transpose = (int8_t)r8(&r);
    s->groove = (uint8_t)r8(&r);
    s->live_quantize = (uint8_t)r8(&r);
    rbytes(&r, s->track_kind, PT_TRACKS);
    rbytes(&r, s->song, PT_SONG_ROWS * PT_TRACKS);
    for (i = 0; i < PT_CHAINS; i++) {
        rbytes(&r, s->chain[i].phrase, PT_CHAIN_LEN);
        rbytes(&r, s->chain[i].transpose, PT_CHAIN_LEN);
    }
    for (i = 0; i < PT_PHRASES; i++)
        for (k = 0; k < PT_STEPS; k++) {
            pt_step_t *st = &s->phrase[i].step[k];
            st->note = (uint8_t)r8(&r); st->vel = (uint8_t)r8(&r); st->inst = (uint8_t)r8(&r);
            for (c = 0; c < PT_FX_COLS; c++) { st->fx[c] = (uint8_t)r8(&r); st->fxv[c] = (uint8_t)r8(&r); }
        }
    for (i = 0; i < PT_TABLES; i++)
        for (k = 0; k < PT_TABLE_ROWS; k++) {
            pt_table_row_t *row = &s->table[i].row[k];
            row->transpose = (uint8_t)r8(&r); row->vol = (uint8_t)r8(&r);
            for (c = 0; c < PT_FX_COLS; c++) { row->fx[c] = (uint8_t)r8(&r); row->fxv[c] = (uint8_t)r8(&r); }
        }
    for (i = 0; i < PT_GROOVES; i++) rbytes(&r, s->groove_list[i].ticks, PT_GROOVE_LEN);
    for (i = 0; i < PT_INSTRUMENTS; i++) {
        pt_instrument_t *in = &s->inst[i];
        rbytes(&r, in->name, PT_NAME_LEN);
        in->kind = (uint8_t)r8(&r); in->preset = (uint8_t)r8(&r);
        in->midi_ch = (uint8_t)r8(&r); in->volume = (uint8_t)r8(&r);
        in->transp = (uint8_t)r8(&r); in->table_tic = (uint8_t)r8(&r);
        in->table = (uint8_t)r8(&r); in->used = (uint8_t)r8(&r);
        rbytes(&r, in->param, PT_INST_PARAMS);
        if (in->kind >= PT_KIND_COUNT) in->kind = PT_KIND_KEYS;
    }
    for (i = 0; i < PT_SCENES; i++) {
        rbytes(&r, s->scene[i].name, PT_NAME_LEN);
        s->scene[i].song_row = (uint8_t)r8(&r); s->scene[i].mute_mask = (uint8_t)r8(&r);
        s->scene[i].fx_latch = (uint8_t)r8(&r); s->scene[i].used = (uint8_t)r8(&r);
        /* songs saved before 2026-10-21 never marked a scene used (the SCENE view did not set it),
         * so a scene with anything in it counts as made */
        if (s->scene[i].name[0] || s->scene[i].song_row || s->scene[i].mute_mask || s->scene[i].fx_latch) s->scene[i].used = 1;
    }
    if (version >= 3) rbytes(&r, s->track_vol, PT_TRACKS);
    else for (i = 0; i < PT_TRACKS; i++) s->track_vol[i] = PT_TRACK_VOL_UNITY;   /* before the mixer */
    if (version >= 4) rbytes(&r, s->master, PT_MASTER_KNOBS);
    else { zero(s->master, PT_MASTER_KNOBS); for (i = 0; i < PT_MK_COUNT; i++) s->master[i] = pt_master_default_byte(i); }
    if (r.err) return -6;
    fill_zero_insts(s);
    if (s->bpm < PT_BPM_MIN) s->bpm = PT_BPM_MIN;
    if (s->bpm > PT_BPM_MAX) s->bpm = PT_BPM_MAX;
    if (s->groove >= PT_GROOVES) s->groove = 0;
    if (s->live_quantize > PT_QUANT_NOW) s->live_quantize = PT_QUANT_CHAIN_END;
    for (i = 0; i < PT_TRACKS; i++) if (s->track_kind[i] >= PT_KIND_COUNT) s->track_kind[i] = PT_KIND_KEYS;
    return 0;
}

static uint8_t save_buf[PT_SONG_SAVE_MAX]; /* init/tick only, never audio */

int pt_song_save_slot(const pt_song_t *s, int slot)
{
    int n = pt_song_save(s, save_buf, (int)sizeof save_buf);
    if (n < 0) return n;
    return pt_hal_save(slot, save_buf, n) == 0 ? 0 : -10;
}

int pt_song_load_slot(pt_song_t *s, int slot)
{
    int n = pt_hal_load(slot, save_buf, (int)sizeof save_buf);
    if (n <= 0) return -10;
    return pt_song_load(s, save_buf, n);
}
