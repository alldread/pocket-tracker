#include <time.h>
#include "snd/pt_snd.h"
void pt_snd_synth_hw_host_mix(int16_t *lr, int frames);
/* src/tracker/hal/pt_hal_host.c: the Mac/desktop backend (plain C, clang).
 *
 * Runs the app in simulated time: audio is rendered in PT_BLOCK chunks, the
 * 60 Hz tick/draw happens every 800 frames (48000/60), buttons come from a
 * script file. Output: a 48 kHz stereo WAV, PPM frames, a one line summary.
 *
 *   build/tracker-host --seconds 8 --wav out.wav --frames out_dir --script buttons.txt
 *
 * The 32 voice hardware mixer is simulated in software (linear interpolation,
 * volume 0..255 per side, loop points) and ADDED to the app's own audio after
 * pt_app_render, so host renders match what the Pocket plays.
 */
#ifdef PT_HOST

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "pt_hal_platform.h"

#define PT_HOST_VOICES 32

/* ── software mixer ───────────────────────────────────────────────── */

typedef struct {
    const int16_t *pcm;
    int       samples;
    uint64_t  pos_fp16;      /* sample position, 16.16 */
    uint32_t  step_fp16;     /* rate / 48000, 16.16 */
    int       vol_l, vol_r;  /* 0..255 */
    int       loop_start, loop_end;  /* loop_end <= 0: one shot */
    int       active;
} host_voice_t;

static host_voice_t s_voice[PT_HOST_VOICES];
static int32_t s_mixbuf[PT_BLOCK * 2];

static uint32_t rate_to_step(int rate_hz)
{
    if (rate_hz <= 0) return 0;
    return (uint32_t)(((uint64_t)rate_hz << 16) / PT_RATE);
}

static void mixer_render(int16_t *lr, int frames)
{
    memset(s_mixbuf, 0, sizeof(int32_t) * 2 * (size_t)frames);
    for (int v = 0; v < PT_HOST_VOICES; v++) {
        host_voice_t *vc = &s_voice[v];
        if (!vc->active) continue;
        for (int i = 0; i < frames; i++) {
            int idx = (int)(vc->pos_fp16 >> 16);
            if (idx >= vc->samples) { vc->active = 0; break; }
            int frac = (int)(vc->pos_fp16 & 0xFFFF);
            int s0 = vc->pcm[idx];
            int nidx = idx + 1;
            if (vc->loop_end > 0 && nidx >= vc->loop_end) nidx = vc->loop_start;
            int s1 = (nidx < vc->samples) ? vc->pcm[nidx] : s0;
            int s = s0 + (((s1 - s0) * frac) >> 16);
            s_mixbuf[2 * i]     += (s * vc->vol_l) / 255;
            s_mixbuf[2 * i + 1] += (s * vc->vol_r) / 255;
            vc->pos_fp16 += vc->step_fp16;
            if (vc->loop_end > 0 && (int)(vc->pos_fp16 >> 16) >= vc->loop_end) {
                uint64_t span = (uint64_t)(vc->loop_end - vc->loop_start) << 16;
                if (span == 0) { vc->active = 0; break; }
                vc->pos_fp16 = ((uint64_t)vc->loop_start << 16) + ((vc->pos_fp16 - ((uint64_t)vc->loop_end << 16)) % span);
            }
        }
    }
    for (int i = 0; i < frames * 2; i++) {
        int32_t s = (int32_t)lr[i] + s_mixbuf[i];
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        lr[i] = (int16_t)s;
    }
}

int pt_hal_mix_alloc(int bytes, void **ptr)
{
    if (!ptr) return -1;
    *ptr = NULL;
    if (bytes <= 0) return -1;
    *ptr = calloc(1, (size_t)bytes);
    return *ptr ? 0 : -2;
}

int pt_hal_mix_play(const int16_t *pcm, int samples, int rate_hz, int vol255,
                    int pan0_255, int loop_start, int loop_end)
{
    if (!pcm || samples <= 0 || rate_hz <= 0) return -1;
    int v;
    for (v = 0; v < PT_HOST_VOICES; v++) if (!s_voice[v].active) break;
    if (v == PT_HOST_VOICES) return -1;
    host_voice_t *vc = &s_voice[v];
    vc->pcm = pcm;
    vc->samples = samples;
    vc->pos_fp16 = 0;
    vc->step_fp16 = rate_to_step(rate_hz);
    pt_hal_pan_to_lr(vol255, pan0_255, &vc->vol_l, &vc->vol_r);
    if (loop_end > 0) {
        if (loop_start < 0) loop_start = 0;
        if (loop_end > samples) loop_end = samples;
        if (loop_end <= loop_start) loop_end = 0;
    } else {
        loop_end = 0;
    }
    vc->loop_start = loop_start;
    vc->loop_end = loop_end;
    vc->active = 1;
    return v;
}

void pt_hal_mix_set(int voice, int rate_hz, int vol_l255, int vol_r255)
{
    if (voice < 0 || voice >= PT_HOST_VOICES) return;
    host_voice_t *vc = &s_voice[voice];
    if (rate_hz > 0) vc->step_fp16 = rate_to_step(rate_hz);
    if (vol_l255 < 0) vol_l255 = 0;
    if (vol_l255 > 255) vol_l255 = 255;
    if (vol_r255 < 0) vol_r255 = 0;
    if (vol_r255 > 255) vol_r255 = 255;
    vc->vol_l = vol_l255;
    vc->vol_r = vol_r255;
}

void pt_hal_mix_stop(int voice)
{
    if (voice < 0 || voice >= PT_HOST_VOICES) return;
    s_voice[voice].active = 0;
}

int pt_hal_mix_active(int voice)
{
    if (voice < 0 || voice >= PT_HOST_VOICES) return 0;
    return s_voice[voice].active;
}

/* ── time, log, saves, data ───────────────────────────────────────── */

static uint64_t s_sim_us;          /* simulated clock: advances with rendered audio */
static int s_ahead_blocks, s_ahead_idx;   /* PT_AHEAD, in blocks */
static int16_t *s_ahead_buf;

uint32_t pt_hal_us(void)
{
    /* PT_PROFILE=1: wall clock, so the sound engine's per part meters measure real cost */
    static int real = -1;
    if (real < 0) real = getenv("PT_PROFILE") != NULL;
    if (real) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000000ull + t.tv_nsec / 1000); }
    return (uint32_t)s_sim_us;
}

void pt_hal_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static const char *s_save_dir = "saves";
static const char *s_data_path[3];
static void *s_data_ptr[3];

static int mkdir_p(const char *path)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t n = strlen(tmp);
    if (n == 0) return 0;
    if (tmp[n - 1] == '/') tmp[n - 1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static void save_path(int slot, char *out, int n)
{
    snprintf(out, n, "%s/slot%d.sav", s_save_dir, slot);
}

int pt_hal_save(int slot, const void *data, int len)
{
    if (slot < 0 || slot >= PT_SAVE_SLOTS || len < 0 || len > PT_SAVE_BYTES || !data)
        return -1;
    mkdir_p(s_save_dir);
    char path[1100];
    save_path(slot, path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return -2;
    size_t w = fwrite(data, 1, (size_t)len, f);
    fclose(f);
    return (w == (size_t)len) ? 0 : -3;
}

int pt_hal_load(int slot, void *data, int len)
{
    if (slot < 0 || slot >= PT_SAVE_SLOTS || len < 0 || !data)
        return -1;
    if (len > PT_SAVE_BYTES) len = PT_SAVE_BYTES;
    char path[1100];
    save_path(slot, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return -2;
    size_t r = fread(data, 1, (size_t)len, f);
    fclose(f);
    return (int)r;
}

int pt_hal_data_file(int which, void **ptr, int *len)
{
    if (which < 0 || which > 2 || !ptr || !len) return -1;
    *ptr = NULL; *len = 0;
    if (s_data_ptr[which]) { free(s_data_ptr[which]); s_data_ptr[which] = NULL; }
    if (!s_data_path[which]) return -2;
    FILE *f = fopen(s_data_path[which], "rb");
    if (!f) return -2;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0) { fclose(f); return -4; }
    void *buf = malloc((size_t)size);
    if (!buf) { fclose(f); return -5; }
    size_t got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    s_data_ptr[which] = buf;
    *ptr = buf; *len = (int)got;
    return 0;
}

/* ── script ───────────────────────────────────────────────────────── */

typedef struct { uint32_t ms; int kind; uint32_t arg; } host_event_t;  /* kind: 0 press 1 release 2 key 3 keyup */
static host_event_t *s_events;
static int s_event_count, s_event_cap, s_event_next;

static int btn_from_name(const char *s, uint32_t *out)
{
    static const struct { const char *n; uint32_t m; } tab[] = {
        {"UP", PT_BTN_UP}, {"DOWN", PT_BTN_DOWN}, {"LEFT", PT_BTN_LEFT}, {"RIGHT", PT_BTN_RIGHT},
        {"A", PT_BTN_A}, {"B", PT_BTN_B}, {"X", PT_BTN_X}, {"Y", PT_BTN_Y},
        {"L1", PT_BTN_L1}, {"R1", PT_BTN_R1}, {"L", PT_BTN_L1}, {"R", PT_BTN_R1},
        {"SELECT", PT_BTN_SELECT}, {"START", PT_BTN_START},
    };
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++)
        if (strcasecmp(s, tab[i].n) == 0) { *out = tab[i].m; return 0; }
    return -1;
}

static int event_cmp(const void *a, const void *b)
{
    const host_event_t *x = a, *y = b;
    return (x->ms > y->ms) - (x->ms < y->ms);
}

static int load_script(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "tracker-host: cannot open script %s\n", path); return -1; }
    char line[256];
    int lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *p = line;
        while (isspace((unsigned char)*p)) p++;
        if (*p == 0 || *p == '#') continue;
        char verb[32], arg[64];
        unsigned long ms;
        if (sscanf(p, "%lu %31s %63s", &ms, verb, arg) != 3) {
            fprintf(stderr, "tracker-host: %s:%d: expected '<ms> press|release|key|keyup <ARG>'\n", path, lineno);
            fclose(f); return -1;
        }
        host_event_t ev; ev.ms = (uint32_t)ms;
        if (strcasecmp(verb, "press") == 0 || strcasecmp(verb, "release") == 0) {
            ev.kind = strcasecmp(verb, "press") == 0 ? 0 : 1;
            if (btn_from_name(arg, &ev.arg) != 0) {
                fprintf(stderr, "tracker-host: %s:%d: unknown button %s\n", path, lineno, arg);
                fclose(f); return -1;
            }
        } else if (strcasecmp(verb, "key") == 0 || strcasecmp(verb, "keyup") == 0) {
            ev.kind = strcasecmp(verb, "key") == 0 ? 2 : 3;
            ev.arg = (uint32_t)strtoul(arg, NULL, 16) & 0xFF;
        } else {
            fprintf(stderr, "tracker-host: %s:%d: unknown verb %s\n", path, lineno, verb);
            fclose(f); return -1;
        }
        if (s_event_count == s_event_cap) {
            s_event_cap = s_event_cap ? s_event_cap * 2 : 64;
            s_events = realloc(s_events, sizeof(host_event_t) * (size_t)s_event_cap);
        }
        s_events[s_event_count++] = ev;
    }
    fclose(f);
    qsort(s_events, (size_t)s_event_count, sizeof(host_event_t), event_cmp);
    return 0;
}

/* ── output writers ───────────────────────────────────────────────── */

static void put32(FILE *f, uint32_t v) { uint8_t b[4] = { v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255 }; fwrite(b, 1, 4, f); }
static void put16(FILE *f, uint16_t v) { uint8_t b[2] = { v & 255, (v >> 8) & 255 }; fwrite(b, 1, 2, f); }

static void wav_header(FILE *f, uint32_t frames)
{
    uint32_t data_bytes = frames * 4;
    fwrite("RIFF", 1, 4, f); put32(f, 36 + data_bytes); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); put32(f, 16); put16(f, 1); put16(f, 2);
    put32(f, PT_RATE); put32(f, PT_RATE * 4); put16(f, 4); put16(f, 16);
    fwrite("data", 1, 4, f); put32(f, data_bytes);
}

static int write_ppm(const char *dir, int index, const uint8_t *fb, const uint16_t *pal)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/frame_%05d.ppm", dir, index);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", PT_W, PT_H);
    static uint8_t rgb[PT_W * PT_H * 3];
    for (int i = 0; i < PT_W * PT_H; i++) {
        uint16_t p = pal[fb[i]];
        uint32_t r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
        rgb[3 * i]     = (uint8_t)((r << 3) | (r >> 2));
        rgb[3 * i + 1] = (uint8_t)((g << 2) | (g >> 4));
        rgb[3 * i + 2] = (uint8_t)((b << 3) | (b >> 2));
    }
    fwrite(rgb, 1, sizeof rgb, f);
    fclose(f);
    return 0;
}

/* ── main ─────────────────────────────────────────────────────────── */

static void usage(void)
{
    fprintf(stderr,
        "usage: tracker-host [--seconds N] [--wav out.wav] [--frames dir] [--every N]\n"
        "                    [--script buttons.txt] [--save-dir dir] [--data N path]\n"
        "                    [--expect-sound] [--quiet]\n"
        "  buttons.txt lines: <ms> press|release <UP|DOWN|LEFT|RIGHT|A|B|X|Y|L1|R1|SELECT|START>\n"
        "                     <ms> key|keyup <hex HID usage>\n");
}

int main(int argc, char **argv)
{
    double seconds = 4.0;
    const char *wav_path = NULL, *frames_dir = NULL, *script = NULL;
    int every = 60, expect_sound = 0, quiet = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *next = (i + 1 < argc) ? argv[i + 1] : NULL;
        if (!strcmp(a, "--seconds") && next)   { seconds = atof(next); i++; }
        else if (!strcmp(a, "--wav") && next)  { wav_path = next; i++; }
        else if (!strcmp(a, "--frames") && next) { frames_dir = next; i++; }
        else if (!strcmp(a, "--every") && next) { every = atoi(next); i++; if (every < 1) every = 1; }
        else if (!strcmp(a, "--script") && next) { script = next; i++; }
        else if (!strcmp(a, "--save-dir") && next) { s_save_dir = next; i++; }
        else if (!strcmp(a, "--data") && i + 2 < argc) {
            int which = atoi(argv[i + 1]);
            if (which < 0 || which > 2) { fprintf(stderr, "tracker-host: --data slot must be 0..2\n"); return 2; }
            s_data_path[which] = argv[i + 2]; i += 2;
        }
        else if (!strcmp(a, "--expect-sound")) expect_sound = 1;
        else if (!strcmp(a, "--quiet")) quiet = 1;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else { fprintf(stderr, "tracker-host: unknown argument %s\n", a); usage(); return 2; }
    }
    if (seconds <= 0) { fprintf(stderr, "tracker-host: --seconds must be > 0\n"); return 2; }
    if (script && load_script(script) != 0) return 2;

    FILE *wav = NULL;
    uint32_t total_frames = (uint32_t)(seconds * PT_RATE + 0.5);
    if (wav_path) {
        wav = fopen(wav_path, "wb");
        if (!wav) { fprintf(stderr, "tracker-host: cannot write %s\n", wav_path); return 2; }
        wav_header(wav, total_frames);
    }
    if (frames_dir && mkdir_p(frames_dir) != 0) {
        fprintf(stderr, "tracker-host: cannot create %s\n", frames_dir); return 2;
    }

    static uint8_t  fb[PT_W * PT_H];
    static uint16_t pal[256];
    static int16_t  block[PT_BLOCK * 2];
    pt_buttons_t  b = {0, 0, 0};
    pt_keyboard_t k; memset(&k, 0, sizeof k);
    uint32_t held = 0;

    if (getenv("PT_AHEAD")) {
        s_ahead_blocks = (atoi(getenv("PT_AHEAD")) + PT_BLOCK / 2) / PT_BLOCK;
        if (s_ahead_blocks < 0) s_ahead_blocks = 0;
        if (s_ahead_blocks) s_ahead_buf = calloc((size_t)s_ahead_blocks * PT_BLOCK * 2, sizeof(int16_t));
    }
    pt_app_init();
    /* PT_DRUM_CACHE=0: every drum hit synthesized, none played back from the pads' memory (the A/B
     * guard: the two renders are the same samples) */
    if (getenv("PT_DRUM_CACHE") && atoi(getenv("PT_DRUM_CACHE")) == 0) pt_snd_drum_cache(0);
    if (getenv("PT_MASTER")) {
        /* PT_MASTER=idx:byte,idx:byte sets master knobs (PT_MK_* ids, the song's byte 0..255) after
         * init, for renders with a knob off or at a trial value: PT_MASTER=9:0,12:0,13:128,14:0,15:0,16:0,17:0
         * is every 2026-10-21 bus block off, the bit identity guard against the a109b55 baseline.
         * Anything that is not idx:byte pairs is an error, a trailing stray token included */
        const char *p = getenv("PT_MASTER");
        while (*p) {
            char *end;
            long idx = strtol(p, &end, 10);
            if (end == p || *end != ':') { fprintf(stderr, "tracker-host: PT_MASTER wants idx:byte,idx:byte\n"); return 2; }
            const char *bp = end + 1;
            long byte = strtol(bp, &end, 0);
            if (end == bp || (*end != ',' && *end != '\0')) { fprintf(stderr, "tracker-host: PT_MASTER wants idx:byte,idx:byte (bad token at '%s')\n", p); return 2; }
            pt_snd_master_set((int)idx, (float)(byte < 0 ? 0 : byte > 255 ? 255 : byte) / 255.f);
            p = *end == ',' ? end + 1 : end;
        }
    }

    uint32_t rendered = 0, tick = 0, frames_written = 0;
    int peak_l = 0, peak_r = 0;
    const uint32_t frames_per_tick = PT_RATE / 60;   /* 800 */

    while (rendered < total_frames) {
        /* Tick when the audio clock has reached this tick's boundary. */
        if (rendered >= tick * frames_per_tick) {
            uint32_t ms = (uint32_t)((uint64_t)tick * 1000 / 60);
            uint32_t pressed = 0, released = 0;
            memset(k.keys_pressed, 0, sizeof k.keys_pressed);
            while (s_event_next < s_event_count && s_events[s_event_next].ms <= ms) {
                host_event_t *ev = &s_events[s_event_next++];
                switch (ev->kind) {
                case 0: if (!(held & ev->arg)) pressed |= ev->arg; held |= ev->arg; break;
                case 1: if (held & ev->arg) released |= ev->arg; held &= ~ev->arg; break;
                case 2: k.docked = 1; k.keys[ev->arg >> 5] |= 1u << (ev->arg & 31); k.keys_pressed[ev->arg >> 5] |= 1u << (ev->arg & 31); break;
                case 3: k.docked = 1; k.keys[ev->arg >> 5] &= ~(1u << (ev->arg & 31)); break;
                }
            }
            b.held = held; b.pressed = pressed; b.released = released;
            s_sim_us = (uint64_t)rendered * 1000000ull / PT_RATE;
            pt_app_tick(&b, &k, ms);
            {   /* PT_PROFILE=1 also times the screen: the Pocket pumps audio from the same loop */
                struct timespec da, db2;
                clock_gettime(CLOCK_MONOTONIC, &da);
                pt_app_draw(fb, pal);
                clock_gettime(CLOCK_MONOTONIC, &db2);
                double us = ((db2.tv_sec - da.tv_sec) * 1e9 + (db2.tv_nsec - da.tv_nsec)) / 1000.0;
                static double dmax; if (us > dmax) dmax = us;
                if (tick % 60 == 59 && getenv("PT_PROFILE")) { fprintf(stderr, "draw max %6.0f us (s %u)\n", dmax, tick / 60); dmax = 0; }
            }
            if (frames_dir && (tick % (uint32_t)every) == 0) {
                if (write_ppm(frames_dir, (int)tick, fb, pal) == 0) frames_written++;
            }
            tick++;
        }
        int n = PT_BLOCK;
        struct timespec pa, pb;
        clock_gettime(CLOCK_MONOTONIC, &pa);
        pt_app_render(block, n);
        clock_gettime(CLOCK_MONOTONIC, &pb);
        {   /* PT_PROFILE=1: real render time per second of audio, to spot cost that grows */
            static double win_ns; static uint32_t win_frames;
            win_ns += (pb.tv_sec - pa.tv_sec) * 1e9 + (pb.tv_nsec - pa.tv_nsec); win_frames += (uint32_t)n;
            if (win_frames >= PT_RATE) {
                if (getenv("PT_PROFILE")) {
                    const pt_snd_cycles_t *c = pt_snd_cycles();
                    static uint32_t prev[PT_SND_T_COUNT];
                    fprintf(stderr, "prof %6.1f s  %8.0f us  parts", (double)rendered / PT_RATE, win_ns / 1000.0);
                    for (int i = 0; i < PT_SND_T_COUNT; i++) { fprintf(stderr, " %s %u", pt_snd_cycles_name(i), c->us[i] - prev[i]); prev[i] = c->us[i]; }
                    fprintf(stderr, "\n");
                }
                win_ns = 0; win_frames = 0;
            }
        }
        {   /* L1 + R1 held: the Pocket's diagnostics on the host, so a render gives the model's
             * levels for the tone (CPU path), the beep (mixer path) and the synth note */
            static int diag_prev; static uint32_t diag_phase; static int16_t beep[4800]; static int beep_made;
            int diag = (held & (PT_BTN_L1 | PT_BTN_R1)) == (PT_BTN_L1 | PT_BTN_R1);
            if (diag) {
                static const int16_t tbl[16] = {0,3134,5793,7568,8192,7568,5793,3134,0,-3134,-5793,-7568,-8192,-7568,-5793,-3134};
                for (int i = 0; i < n; i++) {
                    int16_t v = tbl[(diag_phase >> 28) & 15];
                    block[i * 2] = v; block[i * 2 + 1] = v;
                    diag_phase += (uint32_t)(440.0 * 4294967296.0 / 48000.0);
                }
            }
            if (diag && !diag_prev) {
                if (!beep_made) { for (int i = 0; i < 4800; i++) beep[i] = (int16_t)(((i / 24) & 1) ? 6000 : -6000); beep_made = 1; }
                pt_hal_mix_play(beep, 4800, 48000, 255, 128, 0, 0);
            }
            if (diag != diag_prev) pt_snd_synth_hw_diag(diag);
            diag_prev = diag;
        }
        if (s_ahead_blocks) {
            /* PT_AHEAD: the Pocket's audio ring. Our stream reaches the hardware voices this much
             * later than we render it, so they are mixed onto an older block, as on the device */
            int16_t *slot = s_ahead_buf + (size_t)s_ahead_idx * PT_BLOCK * 2, tmp[PT_BLOCK * 2];
            memcpy(tmp, slot, sizeof tmp);
            memcpy(slot, block, sizeof tmp);
            memcpy(block, tmp, sizeof tmp);
            s_ahead_idx = (s_ahead_idx + 1) % s_ahead_blocks;
        }
        mixer_render(block, n);
        pt_snd_synth_hw_host_mix(block, n);   /* the synth sits after the mixer, as on the Pocket */
        for (int i = 0; i < n; i++) {
            int l = abs(block[2 * i]), r = abs(block[2 * i + 1]);
            if (l > peak_l) peak_l = l;
            if (r > peak_r) peak_r = r;
        }
        uint32_t keep = total_frames - rendered;
        if (keep > (uint32_t)n) keep = (uint32_t)n;
        if (wav) fwrite(block, 4, keep, wav);
        rendered += (uint32_t)n;
        s_sim_us = (uint64_t)rendered * 1000000ull / PT_RATE;
    }
    if (wav) fclose(wav);
#ifdef VAF_SAT_STATS
    {
        extern long vaf_sat_hits[8];
        static const char *site[8] = { "hypersaw", "osc mix", "filter v1", "filter states", "filter out", "filter blend", "vca", "pan" };
        fprintf(stderr, "synth saturation hits:");
        for (int i = 0; i < 8; i++) fprintf(stderr, " %s %ld", site[i], vaf_sat_hits[i]);
        fprintf(stderr, "\n");
    }
#endif

    if (!quiet)
        fprintf(stderr, "rendered %u frames (%.2f s), peak L %d R %d, limiter min %.3f, %u ticks, %u frames written%s%s\n",
                total_frames, (double)total_frames / PT_RATE, peak_l, peak_r, (double)pt_snd_limiter_min(), tick, frames_written,
                wav_path ? ", wav " : "", wav_path ? wav_path : "");
    if (expect_sound && peak_l < 100 && peak_r < 100) {
        fprintf(stderr, "tracker-host: FAIL, output is silent\n");
        return 1;
    }
    return 0;
}

#endif /* PT_HOST */

const char *pt_hal_diag(void) { return "HOST"; }

/* The host renders in lock step with its own clock: nothing is waiting to be heard, unless
 * PT_AHEAD=N (frames, rounded to blocks) models the Pocket's audio ring: the stream is then held
 * back N frames before the hardware voices join it (see the main loop). */
uint32_t pt_hal_audio_queued(void) { return (uint32_t)s_ahead_blocks * PT_BLOCK; }
