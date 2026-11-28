/*
 * snd_test.c: offline checks for the sound engines (run by tests/run_snd.sh on the Mac).
 *
 * Every engine renders a WAV into build/snd/ so Ryan can listen; the checks are the ones a machine
 * can do: not silent, no NaN, no limiter action at stock settings, note off goes quiet, the limiter
 * holds at +12 dB in, the kit round-trips, and the cycle counter ranks the engines.
 *
 *   snd_test <out dir> <kit.bin> <wavetables.bin>
 */
#include "../snd/pt_snd.h"
#include "../snd/snd_fx.h"
#include "../snd/snd_kit.h"
#include "../snd/snd_keys.h"
#include "../snd/snd_drums.h"
#include "../snd/snd_hal.h"
#include "snd_hal_stub.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

static int fails, passes;
static const char *outdir = ".";

static void check(int cond, const char *name, const char *detail)
{
    if (cond) passes++; else fails++;
    printf("%s %s%s%s\n", cond ? "PASS" : "FAIL", name, detail && *detail ? "  " : "", detail ? detail : "");
}

/* ---- a growable stereo render buffer and a WAV writer ---- */
typedef struct { int16_t *lr; int frames, cap; } buf_t;

static void buf_reserve(buf_t *b, int frames)
{
    if (b->frames + frames <= b->cap) return;
    int cap = b->cap ? b->cap : 48000;
    while (cap < b->frames + frames) cap *= 2;
    b->lr = (int16_t *)realloc(b->lr, (size_t)cap * 4);
    b->cap = cap;
}

static void wr32(FILE *f, uint32_t v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); fputc((v >> 16) & 255, f); fputc((v >> 24) & 255, f); }
static void wr16(FILE *f, uint32_t v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }

static void write_wav(const buf_t *b, const char *name)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", outdir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("cannot write %s\n", path); return; }
    uint32_t bytes = (uint32_t)b->frames * 4u;
    fwrite("RIFF", 1, 4, f); wr32(f, 36 + bytes); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); wr32(f, 16); wr16(f, 1); wr16(f, 2); wr32(f, 48000); wr32(f, 48000 * 4); wr16(f, 4); wr16(f, 16);
    fwrite("data", 1, 4, f); wr32(f, bytes);
    for (int i = 0; i < b->frames * 2; i++) wr16(f, (uint16_t)b->lr[i]);
    fclose(f);
    printf("      wrote %s (%.2f s)\n", path, b->frames / 48000.0);
}

/* render `frames` more frames into b, in chunks of `chunk` (0 = varied 1..64, the sequencer's habit);
 * with_hw adds the software mixer's voices (samples, hardware keys) */
static int chunk_seq;
static int with_synth;                /* test_wide: the FPGA synth's host stand-in is on, mix it after the mixer */
void pt_snd_synth_hw_host_mix(int16_t *lr, int frames);
static void render(buf_t *b, int frames, int chunk, int with_hw)
{
    buf_reserve(b, frames);
    while (frames > 0) {
        int n = chunk ? chunk : 1 + (chunk_seq++ * 7) % 64;
        if (n > frames) n = frames;
        int16_t *dst = b->lr + (size_t)b->frames * 2;
        pt_snd_render(dst, n);
        if (with_hw) snd_stub_mix_render(dst, n);
        if (with_synth) pt_snd_synth_hw_host_mix(dst, n);
        b->frames += n;
        frames -= n;
    }
}
static void render_s(buf_t *b, double secs, int with_hw) { render(b, (int)(secs * 48000), 0, with_hw); }

static double peak_of(const buf_t *b, double t0, double t1)
{
    int a = (int)(t0 * 48000), z = (int)(t1 * 48000);
    if (z > b->frames) z = b->frames;
    int pk = 0;
    for (int i = a * 2; i < z * 2; i++) { int v = abs(b->lr[i]); if (v > pk) pk = v; }
    return pk / 32768.0;
}

static double rms_of(const buf_t *b, double t0, double t1)
{
    int a = (int)(t0 * 48000), z = (int)(t1 * 48000);
    if (z > b->frames) z = b->frames;
    if (z <= a) return 0.0;
    double acc = 0.0;
    for (int i = a * 2; i < z * 2; i++) acc += (double)b->lr[i] * b->lr[i];
    return sqrt(acc / ((z - a) * 2)) / 32768.0;
}

/* rms of what is left below about 100 Hz (a one pole at 100 Hz over the left channel, settled from 0.1 s before t0) */
static double lf_rms_of(const buf_t *b, double t0, double t1)
{
    int a = (int)(t0 * 48000), z = (int)(t1 * 48000), s = a - 4800;
    if (z > b->frames) z = b->frames;
    if (s < 0) s = 0;
    double y = 0.0, c = 1.0 - exp(-6.283185307179586 * 100.0 / 48000.0), acc = 0.0;
    for (int i = s; i < z; i++) { y += c * (b->lr[2 * i] / 32768.0 - y); if (i >= a) acc += y * y; }
    return z > a ? sqrt(acc / (z - a)) : 0.0;
}
static double db(double ratio);

static void reset_engine(void)
{
    pt_snd_all_off();
    buf_t t = { 0, 0, 0 };
    render_s(&t, 3.0, 1);   /* let every tail die */
    free(t.lr);
    pt_snd_cycles_reset();
}

static char detail[256];
#define D(...) (snprintf(detail, sizeof detail, __VA_ARGS__), detail)

/* ================================================================================= tests */

static void test_silence(void)
{
    buf_t b = { 0, 0, 0 };
    render_s(&b, 0.5, 1);
    check(peak_of(&b, 0, 0.5) == 0.0, "silence: nothing in, nothing out", D("peak %.5f", peak_of(&b, 0, 0.5)));
    check(pt_snd_nan_count() == 0, "silence: no NaN", "");
    free(b.lr);
}

static void test_params(void)
{
    int ok = 1;
    for (int k = 0; k < PT_KIND_COUNT; k++) {
        int n = pt_snd_param_count(k);
        if (k <= PT_KIND_SAMPLE && n <= 0) ok = 0;
        for (int i = 0; i < n; i++) if (!pt_snd_param_name(k, i)[0]) ok = 0;
        if (n > PT_SND_PARAMS) ok = 0;
    }
    /* the tracker's three letter labels (trk/track_kinds.h, what the INSTRUMENT list and the P0..PF
     * commands show) against every engine's own knob names, in the engine's order, all 16 slots */
    int lab_ok = 1;
    char bad[160] = "";
    for (int k = PT_KIND_DRUM; k <= PT_KIND_SYNTH; k++) {
        int n = pt_snd_param_count(k);
        for (int i = 0; i < PT_SND_PARAMS; i++) {
            const char *have = pt_param_label(k, i);
            const char *want = i < n ? pt_param_label_of(pt_snd_param_name(k, i)) : PT_PARAM_LABEL_NONE;
            if (!want || strcmp(have, want) != 0) {
                lab_ok = 0;
                if (!bad[0]) snprintf(bad, sizeof bad, "kind %d slot %d: engine knob '%s', label '%s', wanted '%s'", k, i,
                                      i < n ? pt_snd_param_name(k, i) : "(none)", have, want ? want : "(no label for that name in track_kinds.h)");
            }
        }
    }
    check(lab_ok, "params: the INSTRUMENT list's labels match every engine's knob names and order", lab_ok ? "drum, bass, keys, sample, synth: 16 slots each" : bad);
    check(ok, "params: every kind has named parameters within 16 slots",
          D("drum %d bass %d keys %d sample %d synth %d midi %d", pt_snd_param_count(0), pt_snd_param_count(1),
            pt_snd_param_count(2), pt_snd_param_count(3), pt_snd_param_count(4), pt_snd_param_count(5)));
    pt_snd_param(PT_KIND_BASS, 3, 0, 0x80);
    float v = pt_snd_param_get(PT_KIND_BASS, 3, 0);
    check(fabsf(v - 128.f / 255.f) < 1e-6f, "params: int 0x80 lands near the stock middle", D("%.4f", (double)v));
    pt_snd_param_set(PT_KIND_BASS, 3, 0, 0.45f);
    check(fabsf(pt_snd_param_get(PT_KIND_BASS, 3, 0) - 0.45f) < 1e-6f, "params: float set/get round trip", "");
    check(strcmp(pt_snd_inst_name(PT_KIND_DRUM, 1), "snare") == 0, "params: drum pad names", pt_snd_inst_name(PT_KIND_DRUM, 1));
    check(pt_snd_master_count() >= 8 && pt_snd_master_name(0)[0], "params: master knobs named", pt_snd_master_name(0));
}

/* The SYNTH kind lives on the FPGA voice engine only.  On the host (as on os25) the engine is
 * absent, so every call must be a silent no-op: no CPU fallback, no sound, no mixer voice. */
static void test_synth_no_hw(void)
{
    static const char *want[16] = {
        "osc1 wave", "pulse width", "hypersaw", "spread", "osc2 wave", "osc2 tune", "balance", "sub",
        "noise", "cutoff", "res", "fenv amt", "attack", "decay", "sustain", "release"};
    int names_ok = pt_snd_param_count(PT_KIND_SYNTH) == 16;
    for (int i = 0; i < 16; i++) if (strcmp(pt_snd_param_name(PT_KIND_SYNTH, i), want[i]) != 0) names_ok = 0;
    check(names_ok, "synth: the driver's 16 knob names come through", D("%d params, P9 '%s'", pt_snd_param_count(PT_KIND_SYNTH), pt_snd_param_name(PT_KIND_SYNTH, 9)));
    check(fabsf(pt_snd_param_get(PT_KIND_SYNTH, 6, 9) - pt_snd_synth_hw_param_default(9)) < 1e-6f
          && pt_snd_param_get(PT_KIND_SYNTH, 6, 14) > 0.f,
          "synth: a fresh instrument starts on the driver's lead", D("cutoff %.2f sustain %.2f", (double)pt_snd_param_get(PT_KIND_SYNTH, 6, 9), (double)pt_snd_param_get(PT_KIND_SYNTH, 6, 14)));
    pt_snd_param(PT_KIND_SYNTH, 6, 9, 0x40);
    check(fabsf(pt_snd_param_get(PT_KIND_SYNTH, 6, 9) - 64.f / 255.f) < 1e-6f, "synth: a knob edit is stored", "");
    pt_snd_param_set(PT_KIND_SYNTH, 6, 9, pt_snd_synth_hw_param_default(9));

    reset_engine();
    buf_t b = { 0, 0, 0 };
    int voices0 = snd_stub_mix_active_count();
    pt_snd_note_on(PT_KIND_SYNTH, 6, 64, 110, 6);
    pt_snd_param(PT_KIND_SYNTH, 6, PT_PARAM_PITCH, 2 * 256);
    pt_snd_param(PT_KIND_SYNTH, 6, PT_PARAM_VOLUME, 100);
    pt_snd_param(PT_KIND_SYNTH, 6, PT_PARAM_PAN, -30);
    pt_snd_param(PT_KIND_SYNTH, 6, 3, 0xC0);
    pt_snd_mute(PT_KIND_SYNTH, 1); pt_snd_mute(PT_KIND_SYNTH, 0);
    render_s(&b, 0.3, 1);
    pt_snd_note_off(6);
    render_s(&b, 0.2, 1);
    check(pt_snd_synth_hw_ready() == 0 && peak_of(&b, 0, 0.5) == 0.0 && snd_stub_mix_active_count() == voices0,
          "synth: with no hardware a note is a silent no-op",
          D("ready %d, peak %.5f, mixer voices %d -> %d", pt_snd_synth_hw_ready(), peak_of(&b, 0, 0.5), voices0, snd_stub_mix_active_count()));
    check(pt_snd_nan_count() == 0, "synth: no NaN", "");
    free(b.lr);
}

static void test_drums(void)
{
    buf_t b = { 0, 0, 0 };
    pt_snd_cycles_reset();
    /* the linear chain: the bus glue and the tone shelves off (the shipped bytes drive the limiter) */
    pt_snd_master_set(PT_MK_GLUE, 0.f); pt_snd_master_set(PT_MK_TILT, 128.f / 255.f); pt_snd_master_set(PT_MK_AIR, 0.f);
    for (int p = 0; p < 9; p++) {
        pt_snd_note_on(PT_KIND_DRUM, p, 60, 110, 0);
        render_s(&b, 0.4, 0);
    }
    render_s(&b, 1.6, 0);
    double pk = peak_of(&b, 0, 5.2);
    check(pk > 0.1, "drums: nine pads make sound", D("peak %.3f", pk));
    check(pt_snd_nan_count() == 0, "drums: no NaN", "");
    check(pt_snd_limiter_min() >= 0.999f, "drums: no clipping at stock settings (limiter idle)", D("min gain %.3f", (double)pt_snd_limiter_min()));
    int quiet_pads = 0;
    for (int p = 0; p < 9; p++) if (peak_of(&b, p * 0.4, p * 0.4 + 0.1) < 0.02) quiet_pads++;
    check(quiet_pads == 0, "drums: every pad is audible on its own", D("%d quiet pads", quiet_pads));
    check(rms_of(&b, 4.9, 5.2) < 0.003, "drums: tails die out", D("rms %.5f", rms_of(&b, 4.9, 5.2)));
    write_wav(&b, "drums.wav");
    free(b.lr);
    /* a drum with the plate: the snare's send is 0.25 */
    buf_t c = { 0, 0, 0 };
    pt_snd_param_set(PT_KIND_DRUM, 1, 5, 1.f);
    pt_snd_master_set(3, 1.f);
    pt_snd_master_set(7, 1.f);   /* master level up too: the check is about the tail, not the stock level (0.8 since 2026-10-21) */
    pt_snd_note_on(PT_KIND_DRUM, 1, 60, 120, 0);
    render_s(&c, 2.5, 0);
    double tail = rms_of(&c, 0.8, 1.2);
    check(tail > 0.0005, "plate: a snare through the reverb leaves a tail", D("rms at 0.8-1.2 s %.5f (-60 dB; the mono plate read 0.0011, the stereo one 0.0010)", tail));
    /* stereo since 2026-10-21: Dattorro's left and right tap sets, so the tail differs between the
     * channels (the dry snare is over by 0.5 s; what rings is the wet) */
    {
        double ll = 0.0, rr = 0.0, lr = 0.0;
        for (int i = (int)(0.5 * 48000); i < (int)(1.5 * 48000); i++) {
            double x = c.lr[2 * i], y = c.lr[2 * i + 1];
            ll += x * x; rr += y * y; lr += x * y;
        }
        double corr = (ll > 0 && rr > 0) ? lr / sqrt(ll * rr) : 1.0;
        check(ll > 0 && rr > 0 && corr < 0.9, "plate: the tail rings on both channels and they differ (correlation under 0.9)", D("L/R correlation %.3f, rms L %.4f R %.4f", corr, sqrt(ll / 48000) / 32768, sqrt(rr / 48000) / 32768));
    }
    write_wav(&c, "plate.wav");
    free(c.lr);
    pt_snd_param_set(PT_KIND_DRUM, 1, 5, 0.25f);
    pt_snd_master_set(3, 0.6f);
    reset_engine();
}


/* ---- the drum pads' memory (2026-10-21): a hit played back must be the hit synthesized ---- */
static float dm_pool[DRUM_MEM_SAMPLES];
static drums_t dm_a, dm_b;

/* render one pad's hit (or what is ringing) into x: the plate send (the hats change sides every
 * hit, the send does not pan), in blocks of the odd size bs so hits and memory ends fall mid
 * block; returns the frames until the pad went quiet */
static int dm_render(drums_t *k, int pad, float *x, int max, int bs)
{
    int f = 0;
    memset(x, 0, sizeof(float) * (size_t)max);
    while (f < max && k->d[pad].active) {
        float l[BLOCK] = {0}, r[BLOCK] = {0}, s[BLOCK] = {0};
        int n = max - f < bs ? max - f : bs;
        drums_render(k, l, r, s, n);
        for (int i = 0; i < n; i++) x[f + i] = s[i];
        f += n;
    }
    return f;
}

static int dm_same(const float *a, const float *b, int n) { return memcmp(a, b, sizeof(float) * (size_t)n) == 0; }

static void test_drum_memory(void)
{
    enum { MAXF = 48000 * 6 };
    static float x1[MAXF], x2[MAXF], ref[MAXF];
    int bad = 0, fitbad = 0;
    char lst[256] = "";
    /* every pad: the first hit (synthesized, filling the memory) and the second (played back) are
     * the same samples, and both are what a pad without memory makes */
    for (int p = 0; p < N_PADS; p++) {
        drums_init(&dm_a, dm_pool); drums_init(&dm_b, 0);
        drums_hit(&dm_a, p, 0.9f); int n1 = dm_render(&dm_a, p, x1, MAXF, 37);
        int full = dm_a.mem[p].full, len = (int)dm_a.mem[p].len;
        drums_hit(&dm_a, p, 0.9f); int n2 = dm_render(&dm_a, p, x2, MAXF, 53);
        drums_hit(&dm_b, p, 0.9f); int n3 = dm_render(&dm_b, p, ref, MAXF, 64);
        int last = 0;
        for (int i = 0; i < MAXF; i++) if (ref[i] != 0.f) last = i + 1;
        (void)n2; (void)n3;
        if (!(full && len >= last && len <= n1 && dm_same(x1, x2, MAXF) && dm_same(x1, ref, MAXF))) {
            bad++; snprintf(lst + strlen(lst), sizeof lst - strlen(lst), " %s(%d/%d/%d full %d len %d)", drum_names[p], n1, n2, n3, full, len);
        }
    }
    check(bad == 0, "drum memory: every pad's second hit is its first, sample for sample, and both are the synthesized hit", bad ? lst : "9 pads, odd block sizes");

    /* a retrigger in mid tail: the second hit plays the memory to where the first stopped, then
     * synthesizes on from the saved state; the whole is still the plain hit */
    {
        drums_init(&dm_a, dm_pool); drums_init(&dm_b, 0);
        drums_hit(&dm_a, PD_CRASH, 1.f); dm_render(&dm_a, PD_CRASH, x1, 5003, 41);
        uint32_t len0 = dm_a.mem[PD_CRASH].len;
        drums_hit(&dm_a, PD_CRASH, 1.f); int n2 = dm_render(&dm_a, PD_CRASH, x2, MAXF, 29);
        drums_hit(&dm_b, PD_CRASH, 1.f); int n3 = dm_render(&dm_b, PD_CRASH, ref, MAXF, 64);
        check(dm_same(x2, ref, MAXF) && len0 == 5003 && dm_a.mem[PD_CRASH].full,
              "drum memory: a retrigger in mid tail plays the memory, then synthesizes on exactly",
              D("memory %u after the first hit, %d and %d frames, full %d", len0, n2, n3, dm_a.mem[PD_CRASH].full));
    }

    /* a knob turned while a hit rings: that hit plays on as it was and never writes the memory;
     * the next hit is the new sound (a fresh synthesized hit with the new knob) */
    {
        drums_init(&dm_a, dm_pool); drums_init(&dm_b, 0);
        drums_hit(&dm_a, PD_OPEN, 1.f); dm_render(&dm_a, PD_OPEN, x1, MAXF, 64);   /* the memory holds the hit */
        drums_hit(&dm_a, PD_OPEN, 1.f); dm_render(&dm_a, PD_OPEN, x1, 3000, 64);
        uint32_t len_before = dm_a.mem[PD_OPEN].len, gen_before = dm_a.mem[PD_OPEN].gen;
        drums_set(&dm_a, PD_OPEN, DK_TONE, 0.9f);
        dm_render(&dm_a, PD_OPEN, x1, MAXF, 64);
        int untouched = dm_a.mem[PD_OPEN].len == len_before && dm_a.mem[PD_OPEN].gen == gen_before;
        drums_hit(&dm_a, PD_OPEN, 1.f); int n2 = dm_render(&dm_a, PD_OPEN, x2, MAXF, 47);
        drums_set(&dm_b, PD_OPEN, DK_TONE, 0.9f);
        drums_hit(&dm_b, PD_OPEN, 1.f); int n3 = dm_render(&dm_b, PD_OPEN, ref, MAXF, 64);
        check(untouched && dm_same(x2, ref, MAXF), "drum memory: a knob turned mid ring leaves the memory alone; the next hit is the new sound",
              D("memory untouched %d, %d and %d frames", untouched, n2, n3));
    }

    /* a knob turned before the hit's first sample (a P command on the note's own step) */
    {
        drums_init(&dm_a, dm_pool); drums_init(&dm_b, 0);
        drums_hit(&dm_a, PD_SNARE, 1.f); dm_render(&dm_a, PD_SNARE, x1, MAXF, 64);
        drums_hit(&dm_a, PD_SNARE, 1.f);
        drums_set(&dm_a, PD_SNARE, DK_TUNE, 0.8f);
        int n2 = dm_render(&dm_a, PD_SNARE, x2, MAXF, 64);
        drums_set(&dm_b, PD_SNARE, DK_TUNE, 0.8f);
        drums_hit(&dm_b, PD_SNARE, 1.f); int n3 = dm_render(&dm_b, PD_SNARE, ref, MAXF, 64);
        check(dm_same(x2, ref, MAXF), "drum memory: a knob on the hit's own step starts it over with the new sound", D("%d and %d frames", n2, n3));
    }

    /* the closed hat chokes the open one: a 10 ms fade, the open hat quiet within 15 ms */
    {
        float l[BLOCK], r[BLOCK], sd[BLOCK], first = 0.f, last = 0.f;
        int frames = 0;
        drums_init(&dm_a, dm_pool);
        drums_hit(&dm_a, PD_OPEN, 1.f); dm_render(&dm_a, PD_OPEN, x1, 2000, 64);
        drums_hit(&dm_a, PD_HAT, 1.f);
        while (dm_a.d[PD_OPEN].active && frames < 48000) {
            memset(l, 0, sizeof l); memset(r, 0, sizeof r); memset(sd, 0, sizeof sd);
            drums_render(&dm_a, l, r, sd, 64);
            if (!frames) first = dm_a.d[PD_OPEN].peak;
            last = dm_a.d[PD_OPEN].peak;
            frames += 64;
        }
        check(frames <= 15 * 48 && last < first * 0.01f, "drum memory: the closed hat chokes the open one in 15 ms",
              D("open hat quiet after %d frames (%.1f ms), block peak %.4f first, %.6f last", frames, frames / 48.0, (double)first, (double)last));
    }

    /* the longest DECAY fits every pad's memory, so a whole hit is kept */
    for (int p = 0; p < N_PADS; p++) {
        drums_init(&dm_a, dm_pool);
        drums_set(&dm_a, p, DK_DECAY, 1.f);
        drums_hit(&dm_a, p, 1.f); dm_render(&dm_a, p, x1, MAXF, 64);
        if (!dm_a.mem[p].full) fitbad++;
    }
    check(fitbad == 0, "drum memory: every pad at DECAY FF fits its memory", D("%d pads do not (crash %u of %u)", fitbad, dm_a.mem[PD_CRASH].len, dm_a.mem[PD_CRASH].cap));

    /* a busy pattern, two engines in lockstep (one with memory, one without): kick, closed and open
     * hats with chokes, claps, a snare roll, retriggers mid tail, a TONE move halfway, odd step
     * lengths so hits land mid block. Every sample the same. (The host's PT_DRUM_CACHE=0 render is
     * the same check through the whole mixer.) */
    {
        enum { STEPS = 96, STEP = 2811 };
        static float la[BLOCK], ra[BLOCK], sa[BLOCK], lb[BLOCK], rb[BLOCK], sb[BLOCK];
        int diff = 0, from_mem = 0;
        drums_init(&dm_a, dm_pool); drums_init(&dm_b, 0);
        for (int step = 0; step < STEPS && !diff; step++) {
            int pads[5], np = 0;
            pads[np++] = PD_KICK;
            if (step & 1) pads[np++] = PD_HAT;
            if ((step & 3) == 2) pads[np++] = PD_OPEN;
            if ((step & 7) == 4) pads[np++] = PD_CLAP;
            if (step >= 64) pads[np++] = PD_SNARE;
            if (step == 48) { drums_set(&dm_a, PD_HAT, DK_TONE, 0.8f); drums_set(&dm_b, PD_HAT, DK_TONE, 0.8f); }
            for (int i = 0; i < np; i++) {
                float v = 0.5f + 0.004f * (float)step;
                drums_hit(&dm_a, pads[i], v); drums_hit(&dm_b, pads[i], v);
            }
            for (int f = 0; f < STEP && !diff; ) {
                int n = STEP - f < BLOCK ? STEP - f : BLOCK;
                memset(la, 0, sizeof la); memset(ra, 0, sizeof ra); memset(sa, 0, sizeof sa);
                memset(lb, 0, sizeof lb); memset(rb, 0, sizeof rb); memset(sb, 0, sizeof sb);
                for (int p = 0; p < N_PADS; p++) if (dm_a.d[p].active && dm_a.d[p].pos < dm_a.mem[p].len) from_mem++;
                drums_render(&dm_a, la, ra, sa, n); drums_render(&dm_b, lb, rb, sb, n);
                if (!dm_same(la, lb, n) || !dm_same(ra, rb, n) || !dm_same(sa, sb, n)) diff = step + 1;
                f += n;
            }
        }
        check(!diff && from_mem > 1000, "drum memory: a busy pattern with chokes, retriggers and a knob move is the same with and without it",
              diff ? D("first difference in step %d", diff - 1) : D("%d pad blocks played from memory", from_mem));
    }
}

static void test_bass(void)
{
    buf_t b = { 0, 0, 0 };
    pt_snd_cycles_reset();
    pt_snd_note_on(PT_KIND_BASS, 0, 36, 100, 1); render_s(&b, 0.6, 0); pt_snd_note_off(1); render_s(&b, 0.4, 0);
    pt_snd_note_on(PT_KIND_BASS, 0, 40, 100, 1); render_s(&b, 0.6, 0); pt_snd_note_off(1); render_s(&b, 0.4, 0);
    pt_snd_param_set(PT_KIND_BASS, 0, 4, 0.6f);        /* glide */
    pt_snd_note_on(PT_KIND_BASS, 0, 31, 100, 1); render_s(&b, 0.3, 0);
    pt_snd_note_on(PT_KIND_BASS, 0, 43, 100, 1); render_s(&b, 0.7, 0);
    pt_snd_note_off(1);
    render_s(&b, 1.0, 0);
    check(rms_of(&b, 0.1, 0.5) > 0.02, "bass: a note sounds while held", D("rms %.4f", rms_of(&b, 0.1, 0.5)));
    check(pt_snd_nan_count() == 0, "bass: no NaN", "");
    check(pt_snd_limiter_min() >= 0.999f, "bass: no clipping at stock settings", D("min gain %.3f", (double)pt_snd_limiter_min()));
    check(peak_of(&b, 3.6, 4.0) < 0.001, "bass: note off goes silent", D("peak 3.6-4.0 s %.5f", peak_of(&b, 3.6, 4.0)));
    write_wav(&b, "bass.wav");
    free(b.lr);
    pt_snd_param_set(PT_KIND_BASS, 0, 4, 0.f);
    reset_engine();
}

/* The MIXER: PT_PARAM_TRACK_VOL scales a track (E0 = unity) and pt_snd_track_level meters it. */
static void test_mixer(void)
{
    /* the linear chain: the bus glue and the tone shelves off (the shipped bytes drive the limiter) */
    pt_snd_master_set(PT_MK_GLUE, 0.f); pt_snd_master_set(PT_MK_TILT, 128.f / 255.f); pt_snd_master_set(PT_MK_AIR, 0.f);
    buf_t a = { 0, 0, 0 }, h = { 0, 0, 0 }, m = { 0, 0, 0 };
    pt_snd_note_on(PT_KIND_DRUM, 1, 38, 120, 0); render_s(&a, 0.3, 0);
    float lv0 = pt_snd_track_level(0), lv1 = pt_snd_track_level(1);
    check(lv0 > 0.05f && lv1 < 0.01f, "mixer: a snare on track 1 lights its meter, not track 2's", D("%.3f %.3f", (double)lv0, (double)lv1));
    render_s(&a, 2.0, 0);
    check(pt_snd_track_level(0) < 0.01f, "mixer: the meter falls back in silence", D("%.4f", (double)pt_snd_track_level(0)));
    pt_snd_param(PT_KIND_DRUM, 0, PT_PARAM_TRACK_VOL, 0x70);           /* half of unity */
    pt_snd_note_on(PT_KIND_DRUM, 1, 38, 120, 0); render_s(&h, 0.3, 0);
    double ra = peak_of(&a, 0, 0.3), rh = peak_of(&h, 0, 0.3);
    check(rh > ra * 0.4 && rh < ra * 0.6, "mixer: fader 70 halves the track", D("peak %.3f -> %.3f", ra, rh));
    check(pt_snd_track_level(0) < lv0 * 0.6f, "mixer: the meter follows the fader", D("%.3f", (double)pt_snd_track_level(0)));
    pt_snd_param(PT_KIND_BASS, 2, PT_PARAM_TRACK_VOL, 0);
    render_s(&m, 2.0, 0);                                                /* the snare's reverb tail */
    pt_snd_note_on(PT_KIND_BASS, 0, 40, 100, 2); render_s(&m, 0.4, 0); pt_snd_note_off(2);
    check(peak_of(&m, 2.1, 2.4) < 0.001 && pt_snd_track_level(2) < 0.001f, "mixer: fader 00 silences the bass at once", D("peak %.4f", peak_of(&m, 2.1, 2.4)));
    pt_snd_param(PT_KIND_DRUM, 0, PT_PARAM_TRACK_VOL, 0xE0);
    pt_snd_param(PT_KIND_BASS, 2, PT_PARAM_TRACK_VOL, 0xE0);
    free(a.lr); free(h.lr); free(m.lr);
    reset_engine();
}

static void test_keys_cpu(void)
{
    buf_t b = { 0, 0, 0 };
    check(pt_snd_wavetable_count() == 6, "keys: the wavetable data file loaded (6 tables)", D("%d tables, first '%s'", pt_snd_wavetable_count(), pt_snd_wavetable_name(0)));
    pt_snd_cycles_reset();
    pt_snd_param_set(PT_KIND_KEYS, 0, 8, 0.f);           /* no reverb send: this test listens for the voices alone */
    const int chord[4] = { 60, 64, 67, 71 };
    for (int t = 0; t < 6; t++) {                        /* six tables, one chord each */
        pt_snd_param_set(PT_KIND_KEYS, 0, 0, (t + 0.5f) / 6.f);
        pt_snd_param_set(PT_KIND_KEYS, 0, 1, 0.15f * t);  /* a little morph */
        for (int i = 0; i < 4; i++) pt_snd_note_on(PT_KIND_KEYS, 0, chord[i], 100, 2 + i);
        render_s(&b, 0.7, 0);
        for (int i = 0; i < 4; i++) pt_snd_note_off(2 + i);
        render_s(&b, 0.3, 0);
    }
    render_s(&b, 3.0, 0);                                 /* the stock release (300 ms time constant) needs about 2.3 s to reach -66 dB */
    check(rms_of(&b, 0.1, 0.6) > 0.02, "keys: a chord sounds", D("rms %.4f", rms_of(&b, 0.1, 0.6)));
    check(pt_snd_nan_count() == 0, "keys: no NaN", "");
    check(pt_snd_limiter_min() >= 0.999f, "keys: four voices do not clip at stock settings", D("min gain %.3f", (double)pt_snd_limiter_min()));
    check(peak_of(&b, 8.6, 9.0) < 0.001, "keys: note off goes silent", D("peak %.5f", peak_of(&b, 8.6, 9.0)));
    write_wav(&b, "keys.wav");
    free(b.lr);
    pt_snd_param_set(PT_KIND_KEYS, 0, 0, 0.f);
    pt_snd_param_set(PT_KIND_KEYS, 0, 1, 0.f);
    pt_snd_param_set(PT_KIND_KEYS, 0, 8, 0.2f);

    /* the Juno chorus on the keys: the chorus knob is 0.5 stock; crank it and compare width */
    buf_t c = { 0, 0, 0 };
    pt_snd_param_set(PT_KIND_KEYS, 0, 9, 1.f);
    pt_snd_param_set(PT_KIND_KEYS, 0, 4, 0.7f);            /* pad envelope */
    for (int i = 0; i < 4; i++) pt_snd_note_on(PT_KIND_KEYS, 0, chord[i] - 12, 100, 2 + i);
    render_s(&c, 3.0, 0);
    for (int i = 0; i < 4; i++) pt_snd_note_off(2 + i);
    render_s(&c, 2.0, 0);
    double diff = 0.0, tot = 0.0;
    for (int i = 48000; i < 3 * 48000; i++) { double d = c.lr[2 * i] - c.lr[2 * i + 1]; diff += d * d; tot += (double)c.lr[2 * i] * c.lr[2 * i]; }
    check(diff > 0.01 * tot, "chorus: the keys come out stereo (left differs from right)", D("side/mid energy %.3f", tot > 0 ? diff / tot : 0.0));
    write_wav(&c, "chorus.wav");
    free(c.lr);
    pt_snd_param_set(PT_KIND_KEYS, 0, 9, 0.5f);
    pt_snd_param_set(PT_KIND_KEYS, 0, 4, 0.35f);
    reset_engine();
}

static void test_keys_hw(void)
{
    buf_t b = { 0, 0, 0 };
    check(pt_snd_keys_hw_ready(), "keys hw: the single-cycle bank is in the mixer pool", D("pool used %d bytes", snd_stub_pool_used()));
    pt_snd_param_set(PT_KIND_KEYS, 1, 10, 1.f);          /* instrument 1: hardware engine */
    pt_snd_param_set(PT_KIND_KEYS, 1, 4, 0.5f);
    const int chord[4] = { 60, 64, 67, 71 };
    for (int t = 0; t < 6; t++) {
        pt_snd_param_set(PT_KIND_KEYS, 1, 0, (t + 0.5f) / 6.f);
        pt_snd_param_set(PT_KIND_KEYS, 1, 1, 0.14f * t);
        for (int i = 0; i < 4; i++) pt_snd_note_on(PT_KIND_KEYS, 1, chord[i], 100, 2 + i);
        render_s(&b, 0.1, 1);
        if (t == 0) check(snd_stub_mix_active_count() == 4, "keys hw: four notes = four mixer voices", D("%d voices", snd_stub_mix_active_count()));
        render_s(&b, 0.6, 1);
        for (int i = 0; i < 4; i++) pt_snd_note_off(2 + i);
        render_s(&b, 0.3, 1);
    }
    render_s(&b, 3.5, 1);                                /* the pad release (env 0.5) takes about 2.7 s to reach -48 dB */
    check(rms_of(&b, 0.2, 0.6) > 0.02, "keys hw: a chord sounds through the mixer", D("rms %.4f", rms_of(&b, 0.2, 0.6)));
    check(snd_stub_mix_active_count() == 0, "keys hw: releases end and the voices are freed", D("%d still active", snd_stub_mix_active_count()));
    check(peak_of(&b, 9.2, 9.5) == 0.0, "keys hw: silent after the release", D("peak %.5f", peak_of(&b, 9.2, 9.5)));
    /* pitch: A4 asks the mixer for 440 x 256 Hz */
    pt_snd_note_on(PT_KIND_KEYS, 1, 69, 100, 2);
    render(&b, 64, 64, 1);
    int rate = 0, found = 0;
    for (int v = 0; v < 32 && !found; v++) if (snd_stub_mix_voice(v, &rate, 0, 0)) found = 1;
    check(found && abs(rate - 440 * 256) < 300, "keys hw: A4 plays the 256-sample wave at 440 x 256 Hz", D("rate %d", rate));
    pt_snd_note_off(2);
    write_wav(&b, "keys_hw.wav");
    free(b.lr);
    reset_engine();
}

static void test_samples(void)
{
    buf_t b = { 0, 0, 0 };
    check(pt_snd_kit_count() == 3, "kit: three samples loaded from kit.bin", D("count %d name '%s'", pt_snd_kit_count(), pt_snd_kit_name()));
    check(strcmp(pt_snd_kit_name(), "test kit") == 0, "kit: kit name round-trips", pt_snd_kit_name());
    check(strcmp(pt_snd_inst_name(PT_KIND_SAMPLE, 0), "kick") == 0 && strcmp(pt_snd_inst_name(PT_KIND_SAMPLE, 1), "snare") == 0 &&
          strcmp(pt_snd_inst_name(PT_KIND_SAMPLE, 2), "pad") == 0,
          "kit: names round-trip (tags stripped)", D("'%s' '%s' '%s'", pt_snd_inst_name(PT_KIND_SAMPLE, 0), pt_snd_inst_name(PT_KIND_SAMPLE, 1), pt_snd_inst_name(PT_KIND_SAMPLE, 2)));
    /* the directory itself, through the format header */
    void *kp = 0; int kl = 0;
    pt_hal_data_file(PT_SND_DATA_KIT, &kp, &kl);
    pt_kit_entry_t e0, e1, e2;
    int ok = pt_kit_entry((const uint8_t *)kp, kl, 0, &e0) == 0 && pt_kit_entry((const uint8_t *)kp, kl, 1, &e1) == 0 && pt_kit_entry((const uint8_t *)kp, kl, 2, &e2) == 0;
    check(ok && e0.rate == 44100 && e1.rate == 48000 && e2.rate == 22050, "kit: rates round-trip", D("%u %u %u", e0.rate, e1.rate, e2.rate));
    check(ok && e0.root == 36 && e1.root == 62 && e2.root == 60, "kit: root notes round-trip (_r36, D3 = 62, default 60)", D("%d %d %d", e0.root, e1.root, e2.root));
    check(ok && e0.choke == 1 && e1.choke == 1 && e2.choke == 0, "kit: choke groups round-trip", D("%d %d %d", e0.choke, e1.choke, e2.choke));
    check(ok && (e2.flags & PT_KIT_FLAG_LOOP) && e2.loop_start == 200 && e2.loop_end == 2200 && !(e0.flags & PT_KIT_FLAG_LOOP),
          "kit: the 'smpl' loop points round-trip", D("flags %d loop %d..%d", e2.flags, e2.loop_start, e2.loop_end));
    check(ok && e0.samples == 13230 && e1.samples == 9600 && e2.samples == 2205, "kit: sample counts round-trip (stereo folded)", D("%u %u %u", e0.samples, e1.samples, e2.samples));

    /* play: kick, then a snare in the same choke group stops it */
    pt_snd_note_on(PT_KIND_SAMPLE, 0, 36, 120, 4);
    render(&b, 64, 64, 1);
    int kick_voice = -1;
    for (int v = 0; v < 32; v++) if (snd_stub_mix_voice(v, 0, 0, 0)) kick_voice = v;
    render_s(&b, 0.15, 1);
    pt_snd_note_on(PT_KIND_SAMPLE, 1, 62, 120, 5);
    render(&b, 64, 64, 1);
    /* one voice left and it is the snare (48000 Hz at its root), so the kick was choked (the snare may reuse its slot) */
    int left_rate = 0;
    for (int v = 0; v < 32; v++) { int r; if (snd_stub_mix_voice(v, &r, 0, 0)) left_rate = r; }
    check(kick_voice >= 0 && snd_stub_mix_active_count() == 1 && abs(left_rate - 48000) < 10, "samples: a choke group hit stops the other voice",
          D("kick was voice %d; %d voice left at %d Hz", kick_voice, snd_stub_mix_active_count(), left_rate));
    render_s(&b, 0.4, 1);
    /* pitch: the kick a fifth up asks for 44100 x 2^(7/12) */
    pt_snd_note_on(PT_KIND_SAMPLE, 0, 43, 120, 4);
    render(&b, 64, 64, 1);
    int rate = 0;
    for (int v = 0; v < 32; v++) { int r; if (snd_stub_mix_voice(v, &r, 0, 0) && abs(r - 66083) < 100) rate = r; }
    check(rate != 0, "samples: pitch by rate (kick +7 semitones = 66083 Hz)", D("found %d", rate));
    render_s(&b, 0.5, 1);
    /* the loop plays until note off, then releases over a few ticks */
    pt_snd_note_on(PT_KIND_SAMPLE, 2, 72, 100, 6);
    render_s(&b, 1.0, 1);
    check(snd_stub_mix_active_count() >= 1 && rms_of(&b, 1.9, 2.1) > 0.01, "samples: a looped sample keeps playing", D("%d voices, rms %.4f", snd_stub_mix_active_count(), rms_of(&b, 1.9, 2.1)));
    pt_snd_note_off(6);
    render_s(&b, 0.5, 1);
    check(snd_stub_mix_active_count() == 0, "samples: note off releases the loop", D("%d voices left", snd_stub_mix_active_count()));
    double pk = peak_of(&b, 0, 3.5);
    check(pk > 0.1, "samples: the kit is audible", D("peak %.3f", pk));
    write_wav(&b, "sample.wav");

    /* the hardware event queue: with 4096 frames queued ahead of the ear (the Pocket's ring), a
     * hardware voice's note waits until the playhead is within 192 frames of its stream position,
     * so it lands with the drums instead of 85 ms before them */
    snd_stub_set_queued(4096);
    pt_snd_note_on(PT_KIND_SAMPLE, 0, 36, 120, 4);
    check(pt_snd_hw_queued() == 1 && snd_stub_mix_active_count() == 0, "queue: a sample note waits for the audio ring",
          D("%d queued, %d voices", pt_snd_hw_queued(), snd_stub_mix_active_count()));
    render(&b, 3776, 64, 1);                       /* 4096 - 192 - 128: still 2.7 ms early */
    check(pt_snd_hw_queued() == 1 && snd_stub_mix_active_count() == 0, "queue: still waiting just before its moment",
          D("%d queued, %d voices", pt_snd_hw_queued(), snd_stub_mix_active_count()));
    render(&b, 256, 64, 1);
    check(pt_snd_hw_queued() == 0 && snd_stub_mix_active_count() == 1, "queue: the note starts as its sample is heard",
          D("%d queued, %d voices", pt_snd_hw_queued(), snd_stub_mix_active_count()));
    pt_snd_note_off(4);
    check(pt_snd_hw_queued() == 1, "queue: its note off waits in line too", D("%d queued", pt_snd_hw_queued()));
    pt_snd_param(PT_KIND_SAMPLE, 4, PT_PARAM_VOLUME, 64);
    check(pt_snd_hw_queued() == 2, "queue: a volume change on that track waits behind it", D("%d queued", pt_snd_hw_queued()));
    render_s(&b, 0.5, 1);
    check(pt_snd_hw_queued() == 0 && snd_stub_mix_active_count() == 0, "queue: both land and the voice is gone",
          D("%d queued, %d voices", pt_snd_hw_queued(), snd_stub_mix_active_count()));
    snd_stub_set_queued(0);
    pt_snd_note_on(PT_KIND_SAMPLE, 0, 36, 120, 4);
    check(pt_snd_hw_queued() == 0 && snd_stub_mix_active_count() == 1, "queue: with nothing queued ahead a note plays at once",
          D("%d queued, %d voices", pt_snd_hw_queued(), snd_stub_mix_active_count()));
    pt_snd_note_off(4);
    render_s(&b, 0.5, 1);
    free(b.lr);
    reset_engine();
}

/* a little pattern: four on the floor with a bass line and a keys stab, 2 bars at 120 */
static void pattern_bar(buf_t *b, int with_hw)
{
    static const int bassline[8] = { 36, 36, 43, 36, 41, 41, 43, 46 };
    for (int step = 0; step < 16; step++) {
        if (step % 4 == 0) pt_snd_note_on(PT_KIND_DRUM, 0, 60, 120, 0);
        if (step % 8 == 4) pt_snd_note_on(PT_KIND_DRUM, 1, 60, 100, 0);
        if (step % 2 == 1) pt_snd_note_on(PT_KIND_DRUM, 3, 60, 70, 0);
        if (step % 2 == 0) pt_snd_note_on(PT_KIND_BASS, 0, bassline[step / 2], 100, 1);
        if (step % 2 == 1) pt_snd_note_off(1);
        if (step == 0 || step == 10) { pt_snd_note_on(PT_KIND_KEYS, 0, 67, 90, 2); pt_snd_note_on(PT_KIND_KEYS, 0, 72, 90, 3); }
        if (step == 4 || step == 14) { pt_snd_note_off(2); pt_snd_note_off(3); }
        render(b, 6000, 0, with_hw);     /* a 1/16 at 120 bpm */
    }
}

static void test_throws(void)
{
    buf_t b = { 0, 0, 0 };
    pt_snd_set_tempo(120.f);
    pt_snd_cycles_reset();
    pattern_bar(&b, 0);                                   /* bar 1 dry, 2 s */
    double dry = rms_of(&b, 0.5, 2.0);
    pt_snd_fx_throw(PT_FX_FILTER_SWEEP, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_FILTER_SWEEP, 0);   /* 2-4 s */
    pattern_bar(&b, 0);                                   /* 4-6 s recover */
    pt_snd_fx_throw(PT_FX_STUTTER, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_STUTTER, 0);             /* 6-8 s */
    pattern_bar(&b, 0);                                   /* 8-10 s */
    pt_snd_fx_throw(PT_FX_TAPE_STOP, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_TAPE_STOP, 0);         /* 10-12 s */
    pattern_bar(&b, 0);                                   /* 12-14 s */
    pt_snd_fx_throw(PT_FX_REVERB_WASH, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_REVERB_WASH, 0);     /* 14-16 s */
    pattern_bar(&b, 0);                                   /* 16-18 s */
    pt_snd_note_off(1); pt_snd_note_off(2); pt_snd_note_off(3);
    render_s(&b, 2.0, 0);
    check(pt_snd_nan_count() == 0, "throws: no NaN through every throw", "");
    check(dry > 0.03, "throws: the pattern itself plays", D("dry rms %.4f", dry));
    /* filter sweep: the top end goes away. Compare high-frequency energy (first difference) swept vs dry. */
    double hf_dry = 0.0, hf_swept = 0.0;
    for (int i = (int)(1.0 * 48000); i < (int)(2.0 * 48000); i++) { double d = b.lr[2 * i] - b.lr[2 * i - 2]; hf_dry += d * d; }
    for (int i = (int)(3.5 * 48000); i < (int)(4.0 * 48000); i++) { double d = b.lr[2 * i] - b.lr[2 * i - 2]; hf_swept += d * d; }
    hf_swept *= 2.0;
    check(hf_swept < 0.5 * hf_dry, "throws: filter sweep removes the top end", D("hf energy swept/dry %.3f", hf_dry > 0 ? hf_swept / hf_dry : 0.0));
    check(rms_of(&b, 6.5, 8.0) > 0.02, "throws: stutter keeps sound going", D("rms %.4f", rms_of(&b, 6.5, 8.0)));
    double tape_end = rms_of(&b, 11.6, 12.0), tape_start = rms_of(&b, 10.0, 10.4);
    check(tape_end < 0.3 * tape_start, "throws: tape stop winds down to quiet", D("rms start %.4f end %.4f", tape_start, tape_end));
    check(rms_of(&b, 12.5, 14.0) > 0.03, "throws: the pattern is back after the tape stop", D("rms %.4f", rms_of(&b, 12.5, 14.0)));
    double wash_tail = rms_of(&b, 18.5, 19.0), dry_tail = rms_of(&b, 19.5, 20.0);
    check(wash_tail > 0.001, "throws: reverb wash leaves a tail", D("rms %.4f then %.4f", wash_tail, dry_tail));
    /* the 2026-10-21 throws, each for a bar with a recovery bar after (the exact numbers are measured
     * on the fx_t alone in test_new_throws; here they run through the whole engine) */
    pattern_bar(&b, 0);                                   /* 20-22 s dry again */
    pt_snd_fx_throw(PT_FX_DELAY_THROW, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_DELAY_THROW, 0);   /* 22-24 s */
    pattern_bar(&b, 0);                                   /* 24-26 s: the echoes ring over the pattern */
    pt_snd_fx_throw(PT_FX_LOW_CUT, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_LOW_CUT, 0);           /* 26-28 s */
    pattern_bar(&b, 0);                                   /* 28-30 s */
    pt_snd_fx_throw(PT_FX_HIGH_CUT, 1); pattern_bar(&b, 0); pt_snd_fx_throw(PT_FX_HIGH_CUT, 0);         /* 30-32 s */
    pattern_bar(&b, 0);                                   /* 32-34 s */
    pt_snd_note_off(1); pt_snd_note_off(2); pt_snd_note_off(3);
    render_s(&b, 2.0, 0);
    check(pt_snd_nan_count() == 0, "throws: no NaN through the delay, low cut and high cut", "");
    double lf_dry = lf_rms_of(&b, 21.0, 22.0), lf_cut = lf_rms_of(&b, 27.5, 28.0);
    check(lf_cut < 0.5 * lf_dry, "throws: low cut takes the lows out of the mix", D("below 100 Hz rms %.4f -> %.4f (%.1f dB)", lf_dry, lf_cut, db(lf_cut * lf_cut / (lf_dry * lf_dry))));
    double hf_dry2 = 0.0, hf_cut = 0.0;
    for (int i = (int)(21.0 * 48000); i < (int)(22.0 * 48000); i++) { double d = b.lr[2 * i] - b.lr[2 * i - 2]; hf_dry2 += d * d; }
    for (int i = (int)(31.5 * 48000); i < (int)(32.0 * 48000); i++) { double d = b.lr[2 * i] - b.lr[2 * i - 2]; hf_cut += d * d; }
    hf_cut *= 2.0;
    check(hf_cut < 0.5 * hf_dry2, "throws: high cut takes the top out of the mix", D("hf energy cut/dry %.3f", hf_dry2 > 0 ? hf_cut / hf_dry2 : 0.0));
    check(rms_of(&b, 28.5, 30.0) > 0.03 && rms_of(&b, 32.5, 34.0) > 0.03, "throws: the mix is back after each cut", D("rms %.4f %.4f", rms_of(&b, 28.5, 30.0), rms_of(&b, 32.5, 34.0)));
    write_wav(&b, "throws.wav");
    free(b.lr);
    reset_engine();
}

/* ---- the three master bus throws of 2026-10-21 (delay, low cut, high cut), measured on an fx_t
 * directly so the numbers are the throw's own: no engines, no plate, nothing else in the way ---- */
static fx_t thr_fx;                                  /* 460 KB of rings, so static */
#define THR_MAX_FRAMES (8 * 48000)
static float thr_l[THR_MAX_FRAMES], thr_r[THR_MAX_FRAMES];

/* energy of x[a..z) at hz: |sum x cos|^2 + |sum x sin|^2, over a whole number of cycles */
static double band_energy(const float *x, int a, int z, double hz)
{
    double c = 0.0, s = 0.0;
    for (int i = a; i < z; i++) { double ph = 6.283185307179586 * hz * i / 48000.0; c += (double)x[i] * cos(ph); s += (double)x[i] * sin(ph); }
    return c * c + s * s;
}
static double max_step(const float *x, int a, int z)
{
    double m = 0.0;
    for (int i = a + 1; i < z; i++) { double d = fabs((double)x[i] - (double)x[i - 1]); if (d > m) m = d; }
    return m;
}
static double frms(const float *x, int a, int z)
{
    double acc = 0.0;
    for (int i = a; i < z; i++) acc += (double)x[i] * (double)x[i];
    return z > a ? sqrt(acc / (z - a)) : 0.0;
}
static double db(double ratio) { return ratio > 0.0 ? 10.0 * log10(ratio) : -999.0; }

typedef float (*sig_fn)(int i);
typedef int (*held_fn)(int i);
/* fx_process over sig() in 64 frame blocks, throw `id` held where held() says so (every throw off otherwise) */
static void run_fx(int frames, sig_fn sig, int id, held_fn held)
{
    for (int i = 0; i < frames; i += 64) {
        int n = frames - i < 64 ? frames - i : 64;
        if (id >= 0) fx_throw(&thr_fx, id, held(i));
        for (int k = 0; k < n; k++) thr_l[i + k] = thr_r[i + k] = sig(i + k);
        fx_process(&thr_fx, thr_l + i, thr_r + i, n);
    }
}
static float sig_two_tones(int i) { return 0.3f * sinf(6.2831853f * 50.f * (float)i / 48000.f) + 0.3f * sinf(6.2831853f * 8000.f * (float)i / 48000.f); }
static float sig_100(int i) { return 0.5f * sinf(6.2831853f * 100.f * (float)i / 48000.f); }
static float sig_impulse(int i) { return i == 1000 ? 0.5f : 0.f; }
static float sig_burst(int i) { return i < 24000 ? 0.3f * sinf(6.2831853f * 1000.f * (float)i / 48000.f) : 0.f; }
static float sig_zero(int i) { (void)i; return 0.f; }
static int held_half_to_two(int i) { return i >= 24000 && i < 96000; }      /* on 0.5 .. 2.0 s */
static int held_toggles(int i) { return (i >= 24000 && i < 60000) || (i >= 72000 && i < 110000); }
static int held_until_06(int i) { return i < 28800; }
static int held_always(int i) { (void)i; return 1; }

static void test_cut_throw(int id, const char *name, double cut_hz, double keep_hz)
{
    /* 0.3 of 50 Hz + 0.3 of 8 kHz; the throw held from 0.5 s to 2.0 s (a sweep takes 1 s), then let go */
    char title[96];
    fx_init(&thr_fx);
    run_fx(3 * 48000, sig_two_tones, id, held_half_to_two);
    const int W = 9600;                                  /* 0.2 s: 10 cycles of 50 Hz, 1600 of 8 kHz */
    double cut_dry = band_energy(thr_l, 24000 - W, 24000, cut_hz), cut_held = band_energy(thr_l, 96000 - W, 96000, cut_hz),
           cut_back = band_energy(thr_l, 144000 - W, 144000, cut_hz);
    double keep_dry = band_energy(thr_l, 24000 - W, 24000, keep_hz), keep_held = band_energy(thr_l, 96000 - W, 96000, keep_hz);
    snprintf(title, sizeof title, "%s: held, the %.0f Hz tone drops by more than 10 dB", name, cut_hz);
    check(cut_held < 0.1 * cut_dry, title, D("%.1f dB", db(cut_held / cut_dry)));
    snprintf(title, sizeof title, "%s: held, the %.0f Hz tone stays", name, keep_hz);
    check(keep_held > 0.7 * keep_dry && keep_held < 1.4 * keep_dry, title, D("%+.2f dB", db(keep_held / keep_dry)));
    snprintf(title, sizeof title, "%s: let go, the %.0f Hz tone is back", name, cut_hz);
    check(cut_back > 0.9 * cut_dry && cut_back < 1.1 * cut_dry, title, D("%+.2f dB", db(cut_back / cut_dry)));
    int nan = 0;
    for (int i = 0; i < 3 * 48000; i++) if (thr_l[i] != thr_l[i]) nan = 1;
    snprintf(title, sizeof title, "%s: no NaN", name);
    check(!nan, title, "");
}

static void test_click(int id, const char *name)
{
    /* a 0.5 sine at 100 Hz, the throw thrown twice and let go twice: no sample step may exceed
     * three times the sine's own largest step (a click is tens of times larger) */
    char title[64];
    fx_init(&thr_fx);
    fx_set_tempo(&thr_fx, 120.f);
    run_fx(3 * 48000, sig_100, id, held_toggles);
    double dry = 0.5 * 2.0 * sin(3.14159265358979 * 100.0 / 48000.0), got = max_step(thr_l, 0, 3 * 48000);
    snprintf(title, sizeof title, "%s: switching never clicks", name);
    check(got < 3.0 * dry, title, D("largest step %.5f, the sine's own %.5f (%.2fx)", got, dry, got / dry));
}

static void test_new_throws(void)
{
    test_cut_throw(PT_FX_LOW_CUT, "low cut", 50.0, 8000.0);
    test_cut_throw(PT_FX_HIGH_CUT, "high cut", 8000.0, 50.0);

    /* delay: at 120 bpm a dotted 1/8 is 0.375 s = 18000 frames. An impulse at frame 1000 must come
     * back at frame 19000 at -6 dB (0.25), then again a delay later at 60 % through the 4 kHz pole */
    fx_init(&thr_fx);
    fx_set_tempo(&thr_fx, 120.f);
    run_fx(2 * 48000, sig_impulse, PT_FX_DELAY_THROW, held_always);
    int first = -1;
    for (int i = 1001; i < 2 * 48000; i++) if (fabsf(thr_l[i]) > 1e-4f) { first = i; break; }
    check(fx_delay_len(&thr_fx) == 18000 && first == 19000, "delay: a dotted 1/8 at 120 bpm comes back 18000 frames later",
          D("len %d, echo at frame %d (impulse at 1000)", fx_delay_len(&thr_fx), first));
    check(first > 0 && fabs((double)thr_l[first] - 0.25) < 0.01, "delay: the echo is the master at -6 dB", D("%.4f", first > 0 ? (double)thr_l[first] : 0.0));
    double e2 = 0.0;
    for (int i = 36990; i < 37100; i++) if (fabs((double)thr_l[i]) > e2) e2 = fabs((double)thr_l[i]);
    check(e2 > 0.04 && e2 < 0.08, "delay: the second repeat is softer (60 % feedback, darkened)", D("peak %.4f at 2 x 18000", e2));
    double between = 0.0;
    for (int i = 1001; i < 19000; i++) if (fabs((double)thr_l[i]) > between) between = fabs((double)thr_l[i]);
    check(between == 0.0, "delay: nothing leaks between the input and its echo", D("peak %.6f", between));
    /* a 1 kHz burst for 0.5 s, the throw let go at 0.6 s: the echoes carry on after the input stops,
     * fade repeat by repeat, and the throw switches itself off once the tail is gone */
    fx_init(&thr_fx);
    fx_set_tempo(&thr_fx, 120.f);
    run_fx(8 * 48000, sig_burst, PT_FX_DELAY_THROW, held_until_06);
    double after = frms(thr_l, 26400, 40800), later = frms(thr_l, 62400, 76800), end = frms(thr_l, 7 * 48000 + 24000, 8 * 48000);
    check(after > 0.05, "delay: sound carries on after the input stops", D("rms 0.55-0.85 s %.4f (input stopped at 0.5 s)", after));
    check(later > 0.002 && later < 0.5 * after, "delay: the tail fades repeat by repeat", D("rms 1.3-1.6 s %.4f", later));
    check(end == 0.0 && thr_fx.dly_active == 0, "delay: the tail ends by itself and the ring goes idle", D("rms 7.5-8 s %.6f, active %d", end, thr_fx.dly_active));

    test_click(PT_FX_LOW_CUT, "low cut");
    test_click(PT_FX_HIGH_CUT, "high cut");
    test_click(PT_FX_DELAY_THROW, "delay");

    /* cost on this host, for the record (the Pocket's own number comes from pt_snd_cycles_log) */
    {
        fx_init(&thr_fx);
        fx_set_tempo(&thr_fx, 120.f);
        clock_t t0 = clock();
        run_fx(THR_MAX_FRAMES, sig_zero, -1, 0);
        double idle = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 * 1000.0 / THR_MAX_FRAMES;
        fx_throw(&thr_fx, PT_FX_LOW_CUT, 1); fx_throw(&thr_fx, PT_FX_HIGH_CUT, 1); fx_throw(&thr_fx, PT_FX_DELAY_THROW, 1);
        t0 = clock();
        run_fx(THR_MAX_FRAMES, sig_100, -1, 0);
        double busy = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 * 1000.0 / THR_MAX_FRAMES;
        printf("      fx_process on this host: %.1f us/1000 frames with every throw off (limiter only), %.1f with low cut + high cut + delay held\n", idle, busy);
    }
}

/* ---- GLUE, the bus compressor (2026-10-21), on the fx_t alone ---- */
static float sig_loud_quiet_loud(int i) { float a = (i >= 48000 && i < 96000) ? 0.05f : 0.5f; return a * sinf(6.2831853f * 1000.f * (float)i / 48000.f); }
static float sig_tilt(int i) { return 0.2f * sinf(6.2831853f * 100.f * (float)i / 48000.f) + 0.2f * sinf(6.2831853f * 8000.f * (float)i / 48000.f); }

static void test_glue(void)
{
    /* a 1 kHz tone at -9 dBFS RMS for a second, -29 for a second, -9 again: the loud parts are
     * pulled down past the threshold, the quiet one only takes the makeup, and the second loud
     * second lands where the first did (the 120 ms release has let go in between) */
    double in_loud = 0.5 / sqrt(2.0), in_quiet = 0.05 / sqrt(2.0);
    double loud[2], quiet[2], again[2];
    for (int pass = 0; pass < 2; pass++) {
        fx_init(&thr_fx);
        fx_set_glue(&thr_fx, pass ? 1.f : 0.4f);           /* the shipped 0x66, then the knob at the top */
        run_fx(3 * 48000, sig_loud_quiet_loud, -1, 0);
        loud[pass] = db(pow(frms(thr_l, 24000, 48000) / in_loud, 2.0));
        quiet[pass] = db(pow(frms(thr_l, 72000, 96000) / in_quiet, 2.0));
        again[pass] = db(pow(frms(thr_l, 120000, 144000) / in_loud, 2.0));
    }
    check(loud[0] < -1.5 && loud[0] > -4.0, "glue: at the shipped setting a -9 dBFS RMS tone is pulled down by a couple of dB", D("%.2f dB (threshold -13.2, 3:1, makeup +0.27)", loud[0]));
    check(quiet[0] > -0.3 && quiet[0] < 0.8, "glue: a -29 dBFS tone only takes the makeup", D("%+.2f dB", quiet[0]));
    check(fabs(again[0] - loud[0]) < 0.3, "glue: the envelope has let go by the next loud second (120 ms release)", D("%.2f then %.2f dB", loud[0], again[0]));
    check(loud[1] < loud[0] - 0.5 && quiet[1] > quiet[0] + 3.0, "glue: at the top of the knob the loud part is pulled down more and the quiet one comes up", D("loud %.2f dB, quiet %+.2f dB", loud[1], quiet[1]));
    int nan = 0;
    for (int i = 0; i < 3 * 48000; i++) if (thr_l[i] != thr_l[i]) nan = 1;
    check(!nan && thr_fx.comp_gain_min > 0.f && thr_fx.comp_gain_min <= 1.f, "glue: no NaN, the meter reads a gain", D("gain min %.3f", (double)thr_fx.comp_gain_min));
    /* GLUE at 0 is a bypass: the samples are the input's, bit for bit */
    fx_init(&thr_fx);
    fx_set_glue(&thr_fx, 0.f);
    run_fx(48000, sig_loud_quiet_loud, -1, 0);
    int same = 1;
    for (int i = 0; i < 48000; i++) if (thr_l[i] != sig_loud_quiet_loud(i)) same = 0;
    check(same, "glue: at 0 the samples pass through untouched", "");
    /* the whole engine with GLUE at E6 (the shipped 99 only touches a full mix): the pattern bar
     * gets glue, not a squash */
    buf_t b = { 0, 0, 0 };
    pt_snd_cycles_reset();
    pt_snd_master_set(PT_MK_GLUE, 0.9f);
    pattern_bar(&b, 0);
    pt_snd_note_off(1); pt_snd_note_off(2); pt_snd_note_off(3);
    render_s(&b, 0.5, 0);
    float cg = pt_snd_comp_gain();      /* the reduction alone: the makeup is not in this number */
    check(cg < 1.f && cg > 0.25f, "glue: on the test pattern at E6 the compressor works but stays gentle (under 12 dB of reduction)", D("deepest reduction %.3f (%.1f dB)", (double)cg, db((double)cg * (double)cg)));
    free(b.lr);
    reset_engine();
}

/* ---- TILT and AIR (2026-10-21): first order shelves, measured against their own analytic response ---- */
/* |H(f)| in dB of the three shelves in cascade, each (b0 + b1 z^-1) / (1 + a1 z^-1) */
static double tone_response_db(const fx_t *f, double hz)
{
    double w = 2.0 * 3.14159265358979 * hz / 48000.0, mag2 = 1.0;
    for (int k = 0; k < 3; k++) {
        double b0 = (double)f->tone_b0[k], b1 = (double)f->tone_b1[k], a1 = (double)f->tone_a1[k];
        double nr = b0 + b1 * cos(w), ni = -b1 * sin(w), dr = 1.0 + a1 * cos(w), di = -a1 * sin(w);
        mag2 *= (nr * nr + ni * ni) / (dr * dr + di * di);
    }
    return db(mag2);
}

/* SPREAD keeps the mono sum and opens the side above 1.5 kHz; DRIVE rounds peaks and passes
 * through at 0 */
static void test_spread_drive(void)
{
    static float l[4800], r[4800], ml[4800], mr[4800];
    fx_t fx;
    uint32_t x = 12345u;
    int i, same = 1;
    double side_hi = 0, side_lo = 0, sum_err = 0;
    for (i = 0; i < 4800; i++) {                       /* mono noise: the same on both sides */
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        l[i] = r[i] = ml[i] = mr[i] = ((int32_t)x >> 8) / 8388608.f * 0.3f;
    }
    fx_init(&fx); fx_set_spread(&fx, 0.f);
    for (i = 0; i < 4800; i += 64) spread_block_test(&fx, l + i, r + i, 64);
    for (i = 0; i < 4800; i++) if (l[i] != ml[i] || r[i] != mr[i]) same = 0;
    check(same, "spread: at 0 the samples pass through untouched", "");
    fx_init(&fx); fx_set_spread(&fx, 1.f);
    for (i = 0; i < 4800; i += 64) spread_block_test(&fx, l + i, r + i, 64);
    for (i = 0; i < 4800; i++) {
        double m = 0.5 * (l[i] + r[i]), sd = 0.5 * (l[i] - r[i]);
        sum_err += fabs(m - ml[i]);
        if (i > 600) side_hi += sd * sd;                /* after the delay line fills */
    }
    check(sum_err / 4800 < 1e-6, "spread: the mono sum is the input, sample for sample", D("mean error %.2e", sum_err / 4800));
    check(side_hi > 1e-4, "spread: the side carries the delayed highs", D("side energy %.4f", side_hi));
    (void)side_lo;
    /* DRIVE: a 0.95 square rounds off, a quiet sine grows; at 0 untouched */
    for (i = 0; i < 4800; i++) { l[i] = r[i] = ml[i] = ((i / 24) & 1) ? 0.95f : -0.95f; }
    fx_init(&fx); fx_set_drive(&fx, 0.f);
    for (i = 0; i < 4800; i += 64) drive_block_test(&fx, l + i, r + i, 64);
    same = 1; for (i = 0; i < 4800; i++) if (l[i] != ml[i]) same = 0;
    check(same, "drive: at 0 the samples pass through untouched", "");
    fx_init(&fx); fx_set_drive(&fx, 0.4f);               /* the shipped 66 */
    for (i = 0; i < 4800; i += 64) drive_block_test(&fx, l + i, r + i, 64);
    float pk = 0.f; int nan = 0;
    for (i = 0; i < 4800; i++) { if (fabsf(l[i]) > pk) pk = fabsf(l[i]); if (l[i] != l[i]) nan = 1; }
    check(!nan && pk < 0.95f * 0.8f, "drive: the 0.95 square's peaks come down by more than 2 dB", D("peak %.3f", (double)pk));
    for (i = 0; i < 4800; i++) l[i] = r[i] = 0.05f * fast_sin2pi((float)(i % 480) / 480.f);
    fx_init(&fx); fx_set_drive(&fx, 0.4f);
    for (i = 0; i < 4800; i += 64) drive_block_test(&fx, l + i, r + i, 64);
    pk = 0.f; for (i = 0; i < 4800; i++) if (fabsf(l[i]) > pk) pk = fabsf(l[i]);
    check(pk > 0.05f * 1.2f, "drive: a quiet sine comes out louder (the body gains while the peaks round)", D("peak %.3f", (double)pk));
}

static void test_tone(void)
{
    const int W = 9600;                                  /* 0.2 s: 20 cycles of 100 Hz */
    fx_init(&thr_fx);
    fx_set_tone(&thr_fx, 128.f / 255.f, 0.f);            /* the byte 0x80: flat */
    run_fx(48000, sig_tilt, -1, 0);
    int same = 1;
    for (int i = 0; i < 48000; i++) if (thr_l[i] != sig_tilt(i)) same = 0;
    check(same && !thr_fx.tone_on, "tone: TILT at 0x80 and AIR at 0 are a bypass, the samples untouched", "");
    double e100 = band_energy(thr_l, 48000 - W, 48000, 100.0), e8k = band_energy(thr_l, 48000 - W, 48000, 8000.0);
    fx_init(&thr_fx);
    fx_set_tone(&thr_fx, 1.f, 0.f);                      /* tilt all the way up */
    run_fx(48000, sig_tilt, -1, 0);
    double t100 = db(band_energy(thr_l, 48000 - W, 48000, 100.0) / e100), t8k = db(band_energy(thr_l, 48000 - W, 48000, 8000.0) / e8k);
    double x100 = tone_response_db(&thr_fx, 100.0), x8k = tone_response_db(&thr_fx, 8000.0);
    check(t100 < -3.0 && fabs(t100 - x100) < 1.0, "tone: TILT up takes 100 Hz down (the 200 Hz shelf at -6 dB)", D("%.2f dB, the shelf's own response says %.2f", t100, x100));
    check(t8k > 3.0 && fabs(t8k - x8k) < 1.0, "tone: TILT up lifts 8 kHz (the 4 kHz shelf at +6 dB)", D("%+.2f dB, the shelf's own response says %+.2f", t8k, x8k));
    fx_init(&thr_fx);
    fx_set_tone(&thr_fx, 0.f, 0.f);                      /* tilt all the way down */
    run_fx(48000, sig_tilt, -1, 0);
    double d100 = db(band_energy(thr_l, 48000 - W, 48000, 100.0) / e100), d8k = db(band_energy(thr_l, 48000 - W, 48000, 8000.0) / e8k);
    check(d100 > 3.0 && d8k < -3.0, "tone: TILT down does the opposite", D("100 Hz %+.2f dB, 8 kHz %+.2f dB", d100, d8k));
    fx_init(&thr_fx);
    fx_set_tone(&thr_fx, 128.f / 255.f, 1.f);            /* air only */
    run_fx(48000, sig_tilt, -1, 0);
    double a100 = db(band_energy(thr_l, 48000 - W, 48000, 100.0) / e100), a8k = db(band_energy(thr_l, 48000 - W, 48000, 8000.0) / e8k);
    double xa8k = tone_response_db(&thr_fx, 8000.0);
    check(a8k > 2.5 && fabs(a8k - xa8k) < 1.0 && fabs(a100) < 0.3, "tone: AIR lifts 8 kHz (half of its +6 dB at the corner) and leaves 100 Hz alone", D("8 kHz %+.2f dB (response %+.2f), 100 Hz %+.2f dB", a8k, xa8k, a100));
    int nan = 0;
    for (int i = 0; i < 48000; i++) if (thr_l[i] != thr_l[i]) nan = 1;
    check(!nan, "tone: no NaN", "");
}

static fx_t lim_fx;   /* big (rings), so static */
static void test_limiter(void)
{
    fx_init(&lim_fx);
    float l[64], r[64];
    float pk = 0.f, rms = 0.f; int cnt = 0;
    float ph = 0.f;
    for (int blk = 0; blk < 48000 / 64; blk++) {
        for (int i = 0; i < 64; i++) {
            float s = 3.98f * sinf(ph);                  /* +12 dB */
            ph += 6.2831853f * 220.f / 48000.f;
            l[i] = s; r[i] = -s;
        }
        fx_process(&lim_fx, l, r, 64);
        for (int i = 0; i < 64; i++) {
            float a = fabsf(l[i]); if (a > pk) pk = a;
            a = fabsf(r[i]); if (a > pk) pk = a;
            rms += l[i] * l[i]; cnt++;
        }
    }
    rms = sqrtf(rms / (float)cnt);
    check(pk <= 1.0f, "limiter: +12 dB in never exceeds full scale", D("peak %.4f", (double)pk));
    check(rms > 0.5f, "limiter: the signal still comes through", D("rms %.3f", (double)rms));
    /* and then silence recovers to unity gain */
    for (int blk = 0; blk < 48000 / 64; blk++) { memset(l, 0, sizeof l); memset(r, 0, sizeof r); fx_process(&lim_fx, l, r, 64); }
    check(lim_fx.lim_gain_min >= 0.999f, "limiter: releases back to unity", D("gain %.3f", (double)lim_fx.lim_gain_min));
}

/* the RMS of both channels over a window given in frames */
static double rms_frames(const buf_t *b, int a, int z)
{
    if (z > b->frames) z = b->frames;
    if (z <= a) return 0.0;
    double acc = 0.0;
    for (int i = a * 2; i < z * 2; i++) acc += (double)b->lr[i] * b->lr[i];
    return sqrt(acc / ((z - a) * 2)) / 32768.0;
}

/* The kick ducker (2026-10-21): every kick dips the bass bus and the CPU keys by DUCK and they come
 * back over DUCK REL; the chip voices (hardware keys, the FPGA synth) dip when the kick is HEARD,
 * which on the Pocket is 4096 frames after this stream renders it. */
static void test_duck(void)
{
    buf_t b = { 0, 0, 0 };
    const int W = 437;                                  /* 9.1 ms: two cycles of A3 */
    float verb = pt_snd_master_get(PT_MK_VERB_LEVEL);
    pt_snd_master_set(PT_MK_VERB_LEVEL, 0.f);          /* the plate's wet would blur the dip */
    pt_snd_master_set(PT_MK_DUCK, 128.f / 255.f);       /* the shipped bytes: -6 dB at the kick, 150 ms back */
    pt_snd_master_set(PT_MK_DUCK_REL, 0.4f);
    pt_snd_master_set(PT_MK_DUCK_SYN, 1.f);
    pt_snd_mute(PT_KIND_DRUM, 1);                      /* the kick keys the ducker but stays out of the output */
    /* the same note twice, a kick half a second in: first ducked, then with DUCK at 0 as the control
     * (the bass's own envelope still drifts about a dB over the first second of a note) */
    double before[2], dip[2], back[2];
    float dg = 1.f;
    for (int pass = 0; pass < 2; pass++) {
        if (pass) pt_snd_master_set(PT_MK_DUCK, 0.f);
        pt_snd_note_on(PT_KIND_BASS, 0, 57, 100, 1);   /* A3 held */
        render(&b, 24000, 64, 0);
        int k = b.frames;
        pt_snd_note_on(PT_KIND_DRUM, 0, 60, 120, 0);   /* the kick */
        render(&b, 64, 64, 0);
        if (!pass) dg = pt_snd_duck_gain();
        render(&b, 24000 - 64, 64, 0);
        before[pass] = rms_frames(&b, k - W, k); dip[pass] = rms_frames(&b, k + 96, k + 96 + W); back[pass] = rms_frames(&b, k + 14400, k + 14400 + W);
        pt_snd_note_off(1);
        render(&b, 9600, 64, 0);
    }
    double d_dip = db(dip[0] * dip[0] / (before[0] * before[0])) - db(dip[1] * dip[1] / (before[1] * before[1]));
    double d_back = db(back[0] * back[0] / (before[0] * before[0])) - db(back[1] * back[1] / (before[1] * before[1]));
    check(d_dip < -5.0, "duck: the bass dips at least 5 dB within 5 ms of the kick", D("%.1f dB against the undicked control", d_dip));
    check(fabs(d_back) < 1.0, "duck: the bass is back within 300 ms", D("%+.2f dB at 300 ms against the control", d_back));
    check(fabs(db(dip[1] * dip[1] / (before[1] * before[1]))) < 0.5, "duck: at depth 0 a kick leaves the bass alone", D("%+.2f dB", db(dip[1] * dip[1] / (before[1] * before[1]))));
    check(dg > 0.45f && dg < 0.55f && pt_snd_duck_gain() == 1.f, "duck: pt_snd_duck_gain reads the pump", D("%.3f one block after the kick, %.3f with depth 0", (double)dg, (double)pt_snd_duck_gain()));
    write_wav(&b, "duck.wav");
    free(b.lr);
    check(pt_snd_nan_count() == 0, "duck: no NaN", "");

    /* a hardware keys voice with the Pocket's 4096 frames queued ahead of the ear: its volume dips
     * when the kick reaches the ear (the queue less HW_MARGIN), not when the kick is rendered */
    buf_t c = { 0, 0, 0 };
    pt_snd_master_set(PT_MK_DUCK, 128.f / 255.f);
    pt_snd_param_set(PT_KIND_KEYS, 1, 10, 1.f);         /* instrument 1: the hardware engine, a pad that holds at 1.0 after its attack */
    pt_snd_param_set(PT_KIND_KEYS, 1, 4, 1.f);
    snd_stub_set_queued(0);
    pt_snd_note_on(PT_KIND_KEYS, 1, 60, 100, 2);
    render(&c, 48000, 64, 1);
    int v0 = 0, v1 = 0, v2 = 0, v3 = 0, r;
    for (int v = 0; v < 32; v++) if (snd_stub_mix_voice(v, &r, &v0, 0)) break;
    snd_stub_set_queued(4096);
    pt_snd_note_on(PT_KIND_DRUM, 0, 60, 120, 0);
    render(&c, 64, 64, 1);
    for (int v = 0; v < 32; v++) if (snd_stub_mix_voice(v, &r, &v1, 0)) break;
    render(&c, 3840 - 64, 64, 1);
    for (int v = 0; v < 32; v++) if (snd_stub_mix_voice(v, &r, &v2, 0)) break;
    render(&c, 128 + 192, 64, 1);                      /* the block that starts 3904 frames after the hit, plus up to three more: the chip side is evaluated every fourth block */
    for (int v = 0; v < 32; v++) if (snd_stub_mix_voice(v, &r, &v3, 0)) break;
    check(v0 >= 20 && v1 == v0 && v2 == v0, "duck: a hardware keys voice holds its volume while the kick is still in the queue",
          D("vol %d, after the hit %d, 3840 frames on %d", v0, v1, v2));
    check(v3 < v0 * 0.6 && v3 > v0 * 0.4, "duck: it dips about 4096 frames after the hit (the 192 margin, then within four blocks), as the kick is heard", D("vol %d -> %d", v0, v3));
    snd_stub_set_queued(0);
    pt_snd_note_off(2);
    render(&c, 4800, 64, 1);
    free(c.lr);
    pt_snd_param_set(PT_KIND_KEYS, 1, 4, 0.5f);
    pt_snd_mute(PT_KIND_DRUM, 0);
    pt_snd_master_set(PT_MK_VERB_LEVEL, verb);
    pt_snd_master_set(PT_MK_DUCK, (float)pt_master_default_byte(PT_MK_DUCK) / 255.f);
    pt_snd_master_set(PT_MK_DUCK_REL, (float)pt_master_default_byte(PT_MK_DUCK_REL) / 255.f);
    pt_snd_master_set(PT_MK_DUCK_SYN, (float)pt_master_default_byte(PT_MK_DUCK_SYN) / 255.f);
    reset_engine();
}

/* L/R correlation over a window, in frames */
static double corr_frames(const buf_t *b, int a, int z)
{
    double ll = 0.0, rr = 0.0, lr = 0.0;
    if (z > b->frames) z = b->frames;
    for (int i = a; i < z; i++) { double x = b->lr[2 * i], y = b->lr[2 * i + 1]; ll += x * x; rr += y * y; lr += x * y; }
    return (ll > 0 && rr > 0) ? lr / sqrt(ll * rr) : 1.0;
}

#ifdef PT_HAVE_SYNTH_ENGINE   /* needs a synth engine behind the SYNTH kind; see snd/snd_synth_none.c */
/* WIDE (2026-10-21) on the FPGA synth's host stand-in (PT_SYNTH_EMU, the bit exact model of a
 * hardware voice): a note takes two voices panned apart and detuned, released together. This runs
 * after test_synth_no_hw, which needs the engine absent, so the driver is started again here. */
static void test_wide(void)
{
    buf_t b = { 0, 0, 0 };
    setenv("PT_SYNTH_EMU", "1", 1);
    int ready = pt_snd_synth_hw_init();
    with_synth = 1;
    check(ready && pt_snd_synth_hw_ready(), "wide: the synth stand-in starts for this test", "");
    pt_snd_master_set(PT_MK_WIDE, 0.f);
    pt_snd_note_on(PT_KIND_SYNTH, 0, 57, 110, 6);
    render(&b, 24000, 64, 1);
    int mono_voices = pt_snd_synth_hw_active();
    double mono_corr = corr_frames(&b, 4800, 24000), mono_rms = rms_frames(&b, 4800, 24000);
    pt_snd_note_off(6);
    render(&b, 48000, 64, 1);
    int mono_left = pt_snd_synth_hw_active();
    pt_snd_master_set(PT_MK_WIDE, 0.6f);               /* the shipped 0x99 */
    int k = b.frames;
    pt_snd_note_on(PT_KIND_SYNTH, 0, 57, 110, 6);
    render(&b, 24000, 64, 1);
    int wide_voices = pt_snd_synth_hw_active();
    double wide_corr = corr_frames(&b, k + 4800, k + 24000), wide_rms = rms_frames(&b, k + 4800, k + 24000);
    pt_snd_note_off(6);
    render(&b, 48000, 64, 1);
    int wide_left = pt_snd_synth_hw_active();
    check(mono_voices == 1 && wide_voices == 2, "wide: a note takes one voice at 0 and two with WIDE up", D("%d then %d voices", mono_voices, wide_voices));
    check(mono_rms > 0.01 && wide_rms > 0.5 * mono_rms && wide_rms < 2.0 * mono_rms, "wide: the pair sits near the single voice's level (0.71 each)", D("rms %.4f -> %.4f", mono_rms, wide_rms));
    check(wide_corr < mono_corr - 0.05 && wide_corr < 0.95, "wide: the pair is wider than the single voice (L/R correlation falls)", D("correlation %.3f -> %.3f", mono_corr, wide_corr));
    check(mono_left == 0 && wide_left == 0, "wide: both voices are freed after the release", D("%d and %d still active", mono_left, wide_left));
    /* WIDE back to 0 while the pair sounds: the note is one voice again, at full volume in the
     * centre (the twin is let go), not a lone half at 0.71 off to one side */
    pt_snd_master_set(PT_MK_WIDE, 0.6f);
    k = b.frames;
    pt_snd_note_on(PT_KIND_SYNTH, 0, 57, 110, 6);
    render(&b, 24000, 64, 1);
    pt_snd_master_set(PT_MK_WIDE, 0.f);
    render(&b, 48000, 64, 1);
    int back_voices = pt_snd_synth_hw_active();
    double back_corr = corr_frames(&b, k + 48000, k + 72000), back_rms = rms_frames(&b, k + 48000, k + 72000);
    pt_snd_note_off(6);
    render(&b, 48000, 64, 1);
    check(back_voices == 1 && back_rms > 0.8 * mono_rms && back_rms < 1.25 * mono_rms && back_corr > 0.99,
          "wide: back to 0 while the pair sounds, the note is one voice at full volume in the centre",
          D("%d voice(s), rms %.4f against %.4f single, correlation %.3f", back_voices, back_rms, mono_rms, back_corr));
    /* with every voice but one busy the note stays single instead of stealing */
    pt_snd_master_set(PT_MK_WIDE, 1.f);
    for (int t = 0; t < 8; t++) pt_snd_note_on(PT_KIND_SYNTH, 0, 48 + t, 100, 8 + t % 8);
    render(&b, 4800, 64, 1);
    int full = pt_snd_synth_hw_active();
    for (int t = 0; t < 8; t++) pt_snd_note_off(8 + t % 8);
    render(&b, 48000, 64, 1);
    check(full == 16 && pt_snd_synth_hw_active() == 0, "wide: eight notes fill the sixteen voices as pairs and all free again", D("%d voices, %d left", full, pt_snd_synth_hw_active()));
    check(pt_snd_nan_count() == 0, "wide: no NaN", "");
    write_wav(&b, "wide.wav");
    free(b.lr);
    pt_snd_master_set(PT_MK_WIDE, (float)pt_master_default_byte(PT_MK_WIDE) / 255.f);
    reset_engine();
}
#endif

static void test_partial_frames(void)
{
    buf_t b = { 0, 0, 0 };
    pt_snd_note_on(PT_KIND_KEYS, 0, 60, 100, 2);
    pt_snd_note_on(PT_KIND_BASS, 0, 36, 100, 1);
    pt_snd_note_on(PT_KIND_DRUM, 4, 60, 100, 0);
    for (int n = 1; n <= 64; n++) render(&b, n, n, 0);
    for (int n = 64; n >= 1; n--) render(&b, n, n, 0);
    render(&b, 1000, 7, 0);
    pt_snd_note_off(1); pt_snd_note_off(2);
    render(&b, 3000, 13, 0);
    check(pt_snd_nan_count() == 0 && peak_of(&b, 0, 0.2) > 0.01, "render: 1..64 frame calls work (the sequencer splits blocks at ticks)", D("peak %.3f", peak_of(&b, 0, 0.2)));
    free(b.lr);
    reset_engine();
}

static void test_cycles(void)
{
    /* everything at once for 8 s, then the ranking */
    buf_t b = { 0, 0, 0 };
    pt_snd_param_set(PT_KIND_KEYS, 0, 9, 1.f);
    pt_snd_cycles_reset();
    for (int bar = 0; bar < 4; bar++) pattern_bar(&b, 0);
    pt_snd_note_off(1); pt_snd_note_off(2); pt_snd_note_off(3);
    const pt_snd_cycles_t *c = pt_snd_cycles();
    printf("      host timing over %u frames (us per 1000 frames; the Pocket's own numbers come from pt_snd_cycles_log on hardware):\n", c->frames);
    int order[PT_SND_T_COUNT];
    for (int i = 0; i < PT_SND_T_COUNT; i++) order[i] = i;
    for (int i = 0; i < PT_SND_T_COUNT; i++)
        for (int j = i + 1; j < PT_SND_T_COUNT; j++)
            if (c->us[order[j]] > c->us[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }
    for (int k = 0; k < PT_SND_T_COUNT; k++) {
        int i = order[k];
        double per_k = c->frames ? (double)c->us[i] * 1000.0 / c->frames : 0.0;
        printf("      %-7s %8.1f us/1000 frames  %5.1f%% of total\n", pt_snd_cycles_name(i), per_k,
               c->us[PT_SND_T_TOTAL] ? 100.0 * c->us[i] / c->us[PT_SND_T_TOTAL] : 0.0);
    }
    double total_ms = c->us[PT_SND_T_TOTAL] / 1000.0, audio_ms = c->frames / 48.0;
    check(c->frames > 0 && c->us[PT_SND_T_TOTAL] > 0, "cycles: the counter counts", D("%.1f ms of CPU for %.1f ms of audio (%.1fx realtime on this Mac)", total_ms, audio_ms, audio_ms / (total_ms > 0 ? total_ms : 1)));
    pt_snd_cycles_log();
    write_wav(&b, "everything.wav");
    free(b.lr);
    pt_snd_param_set(PT_KIND_KEYS, 0, 9, 0.5f);
    reset_engine();
}

int main(int argc, char **argv)
{
    if (argc > 1) outdir = argv[1];
    if (argc > 2 && snd_stub_set_data_file(PT_SND_DATA_KIT, argv[2]) != 0) printf("warning: no kit at %s\n", argv[2]);
    if (argc > 3 && snd_stub_set_data_file(PT_SND_DATA_WAVETABLES, argv[3]) != 0) printf("warning: no wavetables at %s\n", argv[3]);
    pt_snd_init();
    /* keys default to the hardware engine; instrument 0 stays the CPU engine for the tests that
     * listen to the CPU keys, the chorus they feed and the reverb wash (test_keys_hw uses instrument 1) */
    pt_snd_param_set(PT_KIND_KEYS, 0, 10, 0.f);
    test_silence();
    test_params();
    test_synth_no_hw();
    test_drums();
    test_drum_memory();
    test_bass();
    test_mixer();
    test_keys_cpu();
    test_keys_hw();
    test_samples();
    test_throws();
    test_new_throws();
    test_limiter();
    test_duck();
    test_glue();
    test_tone();
    test_spread_drive();
#ifdef PT_HAVE_SYNTH_ENGINE
    test_wide();
#endif
    test_partial_frames();
    test_cycles();
    printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
