/* track_kinds.h: the small shared contract between the tracker (trk/) and the
 * sound engines (snd/). Both sides include this file. Plain C99, no OS calls.
 *
 * trk/ calls the pt_snd_* functions; snd/ implements them. trk/ ships WEAK
 * default stubs (trk/snd_weak.c) so the tracker tests link alone; any strong
 * definition in snd/ replaces them automatically at link time. */
#ifndef PT_TRACK_KINDS_H
#define PT_TRACK_KINDS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Which sound engine an instrument (and a track's mute group) belongs to. */
enum {
    PT_KIND_DRUM = 0,   /* drum pads */
    PT_KIND_BASS,       /* mono bass */
    PT_KIND_KEYS,       /* poly keys */
    PT_KIND_SAMPLE,     /* sample player */
    PT_KIND_SYNTH,      /* the synth voice engine (see snd/snd_synth_none.c) */
    PT_KIND_MIDI_OUT,   /* note out over the link port */
    PT_KIND_COUNT
};

/* Parameter ids for pt_snd_param. 0..15 are the instrument's own parameter
 * slots (what the INSTRUMENT screen edits and the P0..PF row commands set).
 * The ids from PT_PARAM_PITCH up are per track performance parameters the
 * sequencer drives while a note plays. */
enum {
    PT_PARAM_USER0 = 0,          /* instrument parameter slots 0..15 */
    PT_PARAM_USER15 = 15,
    PT_PARAM_PITCH = 0x40,       /* value: pitch offset in 1/256 semitone, signed */
    PT_PARAM_VOLUME = 0x41,      /* value: 0..127 */
    PT_PARAM_PAN = 0x42,         /* value: -64 (left) .. 0 .. 63 (right) */
    PT_PARAM_MUTE = 0x43,        /* value: 1 muted, 0 open (track level) */
    PT_PARAM_TRACK_VOL = 0x44    /* value: 0..255 mixer level of the track (VT1..8, the MIXER
                                  * fader); E0 = unity like the M8, FF = +1.1 dB */
};

/* Performance effects thrown while a button is held (pt_snd_fx_throw).
 * On the Pocket they live on Y + another button (see docs/CONTROLS.md). */
enum {
    PT_FX_FILTER_SWEEP = 0,  /* Y+A     low pass sweeps down and back */
    PT_FX_TAPE_STOP,         /* Y+B     tape stop while held */
    PT_FX_STUTTER,           /* Y+X     stutter / beat repeat */
    PT_FX_REVERB_WASH,       /* Y+UP    reverb send wide open */
    PT_FX_DELAY_THROW,       /* Y+DOWN  delay feedback thrown up */
    PT_FX_LOW_CUT,           /* Y+LEFT  high pass: drop the lows */
    PT_FX_HIGH_CUT,          /* Y+RIGHT low pass: drop the highs */
    PT_FX_THROW_COUNT
};

/* The master (mix bus) knobs: the ids pt_snd_master_set / get take, their screen labels and the
 * byte each song ships with (knob x 255). One table for both sides, so the song, the MIXER's
 * master page and the engines cannot drift (2026-10-21). LEVEL, GLUE, TILT and AIR reach the CPU
 * sounds only (drums, bass, CPU keys, chorus, plate): the chip's synth, hardware keys and samples
 * join the stream after them, and take DUCK SYN and WIDE instead. */
enum {
    PT_MK_VERB_SIZE = 0, PT_MK_VERB_TONE, PT_MK_VERB_PRE, PT_MK_VERB_LEVEL,
    PT_MK_CHORUS_MODE, PT_MK_CHORUS_DEPTH, PT_MK_CHORUS_TONE,
    PT_MK_LEVEL,        /* 0xCC = unity */
    PT_MK_STUTTER,      /* the stutter division: 1/4, 1/8, 1/16, 1/32 */
    PT_MK_DUCK,         /* how far the bass and CPU keys dip on each kick (0 off) */
    PT_MK_DUCK_REL,     /* how fast they come back */
    PT_MK_DUCK_SYN,     /* how much of the dip the chip's synth and keys take */
    PT_MK_GLUE,         /* the bus compressor's threshold (0 off) */
    PT_MK_TILT,         /* 0x80 flat: lows up / highs up */
    PT_MK_AIR,          /* an 8 kHz shelf, up to +6 dB (0 off) */
    PT_MK_WIDE,         /* the synth pad and lead spread over two voices, left and right (0 off) */
    PT_MK_SPREAD,       /* the CPU top end widened: a short delayed copy of the highs on the side (mono safe; 0 off) */
    PT_MK_DRIVE,        /* a soft clipper on the CPU bus before the glue: the kick's peaks rounded (0 off) */
    PT_MK_COUNT
};
#define PT_MASTER_KNOBS 24   /* bytes a song saves; ids past PT_MK_COUNT are spare and ship as 0 */

static inline const char *pt_master_label(int i)
{
    static const char *const lab[PT_MK_COUNT] = {
        "VERB SIZE", "VERB TONE", "VERB PRE", "VERB LEVEL", "CHORUS MODE", "CHORUS DEPTH", "CHORUS TONE",
        "LEVEL", "STUTTER", "DUCK", "DUCK REL", "DUCK SYN", "GLUE", "TILT", "AIR", "WIDE", "SPREAD", "DRIVE" };
    return (i >= 0 && i < PT_MK_COUNT) ? lab[i] : "";
}

static inline uint8_t pt_master_default_byte(int i)
{
    static const uint8_t def[PT_MK_COUNT] = {
        0x80, 0x80, 0x1A, 0x99, 0x26, 0x80, 0xB3,          /* the plate and the Juno chorus as before */
        0xCC, 0x80,                                        /* level unity, stutter 1/16 */
        0x80, 0x66, 0xFF, 0x80, 0x80, 0x00, 0x99, 0x00, 0x66 };        /* duck 6 dB, 150 ms, synths full; glue; tilt flat, air off, wide; spread off; drive (tilt, air and spread cost CPU the Pocket does not have in the snare roll, 2026-10-21) */
    return (i >= 0 && i < PT_MK_COUNT) ? def[i] : 0;
}

/* --- implemented by snd/ (weak stubs in trk/snd_weak.c) ------------------ */

/* Start a note. kind/inst pick the engine and patch, note is MIDI 0..127,
 * vel 1..127, track 0..7 is the voice lane the note owns. Called from the
 * audio context (inside pt_app_render), so it must not allocate or block. */
void pt_snd_note_on(int kind, int inst, int note, int vel, int track);
/* Release whatever note the track is holding. Audio context. */
void pt_snd_note_off(int track);
/* Set a parameter. For PT_PARAM_USER0..15 `inst` is the instrument and the
 * value is 0..255 (0x80 = stock middle). For PT_PARAM_PITCH / VOLUME / PAN /
 * TRACK_VOL the `inst` argument carries the TRACK the voice is on (the
 * prototype has no track argument); PT_PARAM_MUTE mutes the whole kind.
 * Audio context. */
void pt_snd_param(int kind, int inst, int param, int value);
/* Performance effect id on (1) or off (0). Called from the 60 Hz tick (held
 * buttons) and from the audio context when a scene with latched fx lands. */
void pt_snd_fx_throw(int id, int on);
/* Render `frames` interleaved stereo frames into lr. Must fully overwrite the
 * buffer. The sequencer splits a PT_BLOCK block at every tick boundary, so
 * frames is 1..PT_BLOCK, not always 64. */
void pt_snd_render(int16_t *lr, int frames);
/* The MIXER view's meter: track 0..7's recent output peak, 0..1 (1 = full scale), decaying about
 * 24 dB a second. CPU engines (drums per pad, bass, CPU keys) report their real block peaks; the
 * hardware voices (samples, hardware keys, the synth) have no signal on the CPU, so theirs is an
 * estimate from the note's velocity and the fader. 60 Hz tick context; a float read, no locks. */
float pt_snd_track_level(int track);
/* Set up the engines (reads data files, takes pool memory, logs). Called once
 * from pt_app_init, never from the audio context. */
void pt_snd_init(void);
/* Tempo for tempo synced effects (the stutter length). 60 Hz tick context. */
void pt_snd_set_tempo(float bpm);
/* The master knobs (PT_MK_*): count, the engine's name, the value 0..1 and set (byte / 255).
 * The same prototypes as snd/pt_snd.h; trk/ calls set at init, NEW, LOAD, DEMO and from the
 * MIXER's master page. Tick context. */
int   pt_snd_master_count(void);
const char *pt_snd_master_name(int i);
float pt_snd_master_get(int i);
void  pt_snd_master_set(int i, float v01);
/* snd/ may call this from pt_snd_param's PT_PARAM_MUTE handling etc; here so
 * both sides agree on the group a track belongs to. Implemented in trk/. */
int pt_trk_track_kind(int track);

/* --- the INSTRUMENT list's knob labels: one table for both sides -----------
 * The engines name their knobs in snd/ (drum_param_names in snd_drums.c and
 * so on; pt_snd_param_name reports them in the engine's own order). The
 * tracker shows a three letter label per knob in the INSTRUMENT list and as
 * the P0..PF command names in a phrase, and it links without snd/ in its
 * tests, so the labels live here, in the one header both sides include.
 * pt_param_label_of() says which engine knob name each label stands for, and
 * tests/snd_test.c (run_snd.sh) checks every kind and slot against the
 * engine's real names, so a knob reordered or renamed in an engine fails the
 * sound tests instead of mislabelling the screen. Slots past an engine's last
 * knob read "...". No label spells an FX command name (TBL, FIN, DEL, VOL ...)
 * because the phrase's FX column shows them too (trk_song_test checks). */
#define PT_PARAM_LABEL_NONE "..."
static inline const char *pt_param_label(int kind, int i)
{
    static const char *const drum[6]   = { "TUN", "DEC", "TON", "LVL", "PAN", "SND" };
    static const char *const bass[11]  = { "CUT", "RES", "ENV", "DEC", "GLD", "SUB", "WAV", "DRV", "LVL", "SND", "CHO" };
    static const char *const keys[11]  = { "TAB", "MOR", "UNI", "TON", "ENV", "CUT", "RES", "LVL", "SND", "CHO", "ENG" };
    static const char *const smp[8]    = { "TUN", "FNE", "LVL", "PAN", "CHK", "LOP", "GAT", "DEC" };
    /* the hardware synth's 16 knobs in snd_synth_hw.c's order */
    static const char *const synth[16] = { "OS1", "PW", "HYP", "SPR", "OS2", "TUN", "BAL", "SUB",
                                           "NOI", "CUT", "RES", "ENV", "ATK", "DEC", "SUS", "REL" };
    if (i < 0 || i >= 16) return PT_PARAM_LABEL_NONE;
    switch (kind) {
    case PT_KIND_DRUM:   return i < 6 ? drum[i] : PT_PARAM_LABEL_NONE;
    case PT_KIND_BASS:   return i < 11 ? bass[i] : PT_PARAM_LABEL_NONE;
    case PT_KIND_KEYS:   return i < 11 ? keys[i] : PT_PARAM_LABEL_NONE;
    case PT_KIND_SAMPLE: return i < 8 ? smp[i] : PT_PARAM_LABEL_NONE;
    case PT_KIND_SYNTH:  return synth[i];
    default:             return PT_PARAM_LABEL_NONE;
    }
}
/* The label an engine knob name stands for ("cutoff" -> "CUT"); 0 for a name that has none yet. */
static inline const char *pt_param_label_of(const char *knob_name)
{
    static const char *const pairs[][2] = {
        { "tune", "TUN" }, { "decay", "DEC" }, { "tone", "TON" }, { "level", "LVL" }, { "pan", "PAN" },
        { "send", "SND" }, { "cutoff", "CUT" }, { "res", "RES" }, { "env", "ENV" }, { "glide", "GLD" },
        { "sub", "SUB" }, { "wave", "WAV" }, { "drive", "DRV" }, { "chorus", "CHO" }, { "table", "TAB" },
        { "morph", "MOR" }, { "unison", "UNI" }, { "engine", "ENG" }, { "fine", "FNE" }, { "choke", "CHK" },
        { "loop", "LOP" }, { "gate", "GAT" },
        { "osc1 wave", "OS1" }, { "pulse width", "PW" }, { "hypersaw", "HYP" }, { "spread", "SPR" },
        { "osc2 wave", "OS2" }, { "osc2 tune", "TUN" }, { "balance", "BAL" }, { "noise", "NOI" },
        { "fenv amt", "ENV" }, { "attack", "ATK" }, { "sustain", "SUS" }, { "release", "REL" },
    };
    int n = (int)(sizeof pairs / sizeof pairs[0]), p;
    if (!knob_name) return 0;
    for (p = 0; p < n; p++) {
        const char *a = pairs[p][0], *b = knob_name;
        while (*a && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return pairs[p][1];
    }
    return 0;
}

#ifdef __cplusplus
}
#endif
#endif /* PT_TRACK_KINDS_H */
