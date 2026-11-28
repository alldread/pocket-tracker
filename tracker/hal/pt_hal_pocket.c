/* src/tracker/hal/pt_hal_pocket.c: the openfpgaOS (Analogue Pocket) backend.
 *
 * Patterns taken from the SDK demos:
 *   audio   of_audio_write() against the of_audio_free() ring, pumped from the
 *           main loop like src/sdk/of_sdl2.c does (the timer ISR must not ECALL
 *           and the kernel pins it at 1 kHz, see moddemo + of_midi.c), kept at a
 *           small target fill so latency stays low.
 *   mixer   of_mixer_alloc_samples() pool + of_mixer_play/set_vol_lr/set_loop
 *           (wavdemo, moddemo).
 *   video   320x240 8-bit indexed, shadow framebuffer copied into
 *           of_video_surface() and of_video_flip() + of_video_wait_flip() for
 *           60 Hz pacing (triplebuf).
 *   saves   fopen("<app>_<n>.sav") (savea / save_test.h).
 *   data    fopen("slot:N") (fbdemo, moddemo).
 */
#ifndef PT_HOST

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "of.h"
#include "pt_hal_platform.h"

/* How many stereo pairs we keep queued in the OS audio ring. 48 per ms, so
 * 2048 is about 43 ms: enough to ride out one slow frame at 60 Hz (800 pairs)
 * while staying snappy for a tracker. */
#ifndef PT_AUDIO_TARGET_PAIRS
#define PT_AUDIO_TARGET_PAIRS 6144   /* 128 ms (was 85): rides out the snare roll's spikes with the mix bus in; the hardware voice queue follows it */
#endif
/* Never render more than this many blocks in one pump (keeps one pump call
 * bounded even if the ring was found empty). */
#define PT_AUDIO_MAX_BLOCKS_PER_PUMP 64

static int      s_ring_capacity;           /* pairs, measured right after of_audio_init */
static int16_t  s_block[PT_BLOCK * 2] __attribute__((aligned(4)));
static uint8_t  s_fb_stride_ok;
static uint32_t s_pal32[256];
static uint16_t s_pal_prev[256];
static int      s_pal_dirty = 1;
static int      s_have_mixer;
static void    *s_data_ptr[3];
static int      s_data_len[3];

/* diagnostics (shown on the PROJECT view; L1+R1 held = 440 Hz test tone on the
 * PCM stream and a 1 kHz beep on a hardware mixer voice, bypassing the app) */
static uint32_t s_diag_pumps, s_diag_pairs, s_diag_peak, s_diag_render_us;
static uint32_t s_win_us, s_win_pairs, s_win_load, s_diag_min_free = 0x7fffffff;
static int      s_diag_test, s_diag_test_prev, s_diag_beep_voice = -1;
static int16_t *s_diag_beep;          /* 4800 mono samples in the mixer pool */
static uint32_t s_diag_phase;
static char     s_diag_line[128];

/* ── init ─────────────────────────────────────────────────────────── */

void pt_pocket_init(void)
{
    /* Video: boots in 320x240 8-bit indexed. Framebuffer only (no terminal
     * overlay), so printf never scribbles on the tracker screen. */
    of_video_init();
    of_video_set_display_mode(OF_DISPLAY_FRAMEBUFFER);
    {
        of_video_mode_t m;
        of_video_get_mode(&m);
        s_fb_stride_ok = (m.color_mode == OF_VIDEO_MODE_8BIT &&
                          m.width == PT_W && m.height == PT_H &&
                          m.stride == PT_W);
        if (!s_fb_stride_ok)
            printf("[pt] unexpected video mode %ux%u stride %u mode %u\n",
                   m.width, m.height, m.stride, m.color_mode);
    }
    of_video_clear(0);

    /* Hardware mixer (32 voices). */
    s_have_mixer = of_has_feature(OF_HW_MIXER);
    if (s_have_mixer) {
        of_mixer_init(OF_MIXER_MAX_VOICES, OF_MIXER_OUTPUT_RATE);
        of_mixer_set_master_volume(255);
        of_mixer_set_group_volume(OF_MIXER_GROUP_SFX, 255);
        of_mixer_set_group_volume(OF_MIXER_GROUP_MUSIC, 255);
    } else {
        printf("[pt] no hardware mixer on this platform; pt_hal_mix_* are no-ops\n");
    }

    /* Stereo PCM stream. of_audio_free() reports the whole ring while the
     * stream voice is idle, i.e. right after init. */
    of_audio_init();
    s_ring_capacity = of_audio_free();
    if (s_ring_capacity <= 0) s_ring_capacity = OF_AUDIO_RING_PAIRS;
    printf("[pt] audio ring %d pairs, target %d\n", s_ring_capacity, PT_AUDIO_TARGET_PAIRS);

    memset(s_data_ptr, 0, sizeof(s_data_ptr));
    memset(s_data_len, 0, sizeof(s_data_len));
}

/* stereo pairs written to the stream but not yet played: how far the audio runs ahead of the ear */
uint32_t pt_hal_audio_queued(void)
{
    int freep = of_audio_free();
    return (s_ring_capacity > freep) ? (uint32_t)(s_ring_capacity - freep) : 0u;
}

/* ── audio pump ───────────────────────────────────────────────────── */

/* per-part loads over the same 1 s window as NOW (the totals since boot are diluted by the
 * time before Start, when the engines idle) */
typedef struct { uint32_t us[7]; uint32_t frames; uint32_t blocks; } pt_diag_cycles_t;
__attribute__((weak)) const pt_diag_cycles_t *pt_snd_cycles(void);
static uint32_t s_part_prev_us[7], s_part_prev_frames, s_part_load[7];
/* the FPGA synth's counters (snd_synth_hw.c): ticks per audio second should read 48000 */
__attribute__((weak)) int pt_snd_synth_hw_ready(void);
__attribute__((weak)) void pt_snd_synth_hw_stats(uint32_t *samples, uint32_t *overrun, uint32_t *cycles, uint32_t *active);
__attribute__((weak)) void pt_snd_synth_hw_stats2(uint32_t *fifo, uint32_t *master_pct);
__attribute__((weak)) void pt_snd_synth_hw_diag(int on);
static uint32_t s_sy_fifo_min = 0xFFFFFFFFu;
static char s_diag_synth[80];
static uint32_t s_sy_prev, s_sy_rate;

/* The frame line (2026-10-21): where the main loop's time goes over the same window, measured in
 * wall time. DRAW is pt_app_draw, COPY the framebuffer copy and flip, IDLE the time spent waiting
 * for the display (less any audio rendered meanwhile). MAX is the highest NOW and DROPS the pumps
 * that found the ring under one block (the stream ran dry: an audible gap), both since the last
 * Start (pt_hal_diag_reset). */
enum { FR_DRAW, FR_COPY, FR_IDLE, FR_COUNT };
static uint32_t s_fr_us[FR_COUNT], s_fr_pct[FR_COUNT], s_fr_t0;
static uint32_t s_win_max, s_drops;
static int      s_starved, s_counting;
static int      s_diag_dirty = 1, s_sy_dirty = 1;
static char     s_diag_frame[80];

static void win_parts(void)
{
    const pt_diag_cycles_t *c = pt_snd_cycles ? pt_snd_cycles() : 0;
    uint32_t now = of_time_us(), wall = now - s_fr_t0;
    for (int i = 0; i < FR_COUNT; i++) {
        s_fr_pct[i] = (s_fr_t0 && wall) ? (uint32_t)((uint64_t)s_fr_us[i] * 100u / wall) : 0;
        s_fr_us[i] = 0;
    }
    s_fr_t0 = now;
    if (s_win_load > s_win_max) s_win_max = s_win_load;
    s_diag_dirty = s_sy_dirty = 1;
    if (!c) return;
    uint32_t df = c->frames - s_part_prev_frames;
    for (int i = 0; i < 7; i++) {
        uint32_t du = c->us[i] - s_part_prev_us[i];
        s_part_load[i] = df ? (uint32_t)((double)du * 4.8 / (double)df) : 0;
        s_part_prev_us[i] = c->us[i];
    }
    s_part_prev_frames = c->frames;
    if (pt_snd_synth_hw_stats) {
        uint32_t smp, ov, cy, ac;
        pt_snd_synth_hw_stats(&smp, &ov, &cy, &ac);
        s_sy_rate = (uint32_t)((uint64_t)(smp - s_sy_prev) * 48000u / (df ? df : 1u));
        s_sy_prev = smp;
    }
}

void pt_hal_diag_reset(void)
{
    s_win_max = 0; s_drops = 0; s_starved = 0; s_counting = 1;
    s_diag_dirty = 1;
}

void pt_pocket_account_draw(uint32_t us) { s_fr_us[FR_DRAW] += us; }

void pt_pocket_audio_pump(void)
{
    uint32_t t0 = 0, rendered = 0;
    /* a ring found (nearly) empty: the stream voice ran dry since the last pump */
    {
        int queued = s_ring_capacity - of_audio_free();
        if (queued < PT_BLOCK) { if (s_counting && !s_starved) { s_drops++; s_diag_dirty = 1; } s_starved = 1; }
        else s_starved = 0;
    }
    for (int n = 0; n < PT_AUDIO_MAX_BLOCKS_PER_PUMP; n++) {
        int freep = of_audio_free();
        if (freep < (int)s_diag_min_free) s_diag_min_free = (uint32_t)freep;
        int queued = s_ring_capacity - freep;
        if (queued >= PT_AUDIO_TARGET_PAIRS) break;
        if (freep < PT_BLOCK) break;
        /* one clock read around the whole pump, not two per block: of_time_us is a kernel call */
        if (!rendered) t0 = of_time_us();
        pt_app_render(s_block, PT_BLOCK);
        rendered += PT_BLOCK;
        {
            uint32_t pk = 0;
            for (int i = 0; i < PT_BLOCK * 2; i++) { int v = s_block[i]; if (v < 0) v = -v; if ((uint32_t)v > pk) pk = (uint32_t)v; }
            if (pk > s_diag_peak) s_diag_peak = pk;
        }
        if (s_diag_test) {
            /* 440 Hz square-ish sine at -12 dB, written straight into the stream */
            static const int16_t tbl[16] = {0,3134,5793,7568,8192,7568,5793,3134,0,-3134,-5793,-7568,-8192,-7568,-5793,-3134};
            for (int i = 0; i < PT_BLOCK; i++) {
                int16_t v = tbl[(s_diag_phase >> 28) & 15];
                s_block[i * 2] = v; s_block[i * 2 + 1] = v;
                s_diag_phase += (uint32_t)(440.0 * 4294967296.0 / 48000.0);
            }
        }
        of_audio_write(s_block, PT_BLOCK);
        s_diag_pairs += PT_BLOCK;
    }
    if (rendered) {
        uint32_t dt = of_time_us() - t0;
        s_diag_render_us += dt; s_win_us += dt; s_win_pairs += rendered;
        if (s_win_pairs >= 48000) { s_win_load = (uint32_t)((double)s_win_us * 4.8 / (double)s_win_pairs); s_win_us = 0; s_win_pairs = 0; win_parts(); }
    }
    s_diag_pumps++;
}

__attribute__((weak)) unsigned pt_snd_note_count(void);
__attribute__((weak)) int pt_snd_is_inited(void);
__attribute__((weak)) int pt_snd_nan_count(void);
__attribute__((weak)) float pt_snd_limiter_min(void);

/* The readout strings are made once per 1 s window (and on a reset or the test tone), not on every
 * redraw of the PROJECT view: snprintf with the double maths cost about as much as the text. */

/* line 1: the CPU audio load, last second (NOW) and since boot (AVG), with each part's share */
const char *pt_hal_diag(void)
{
    static int tone_was = -1;
    if (s_diag_test != tone_was) { tone_was = s_diag_test; s_diag_dirty = 1; }
    if (!s_diag_dirty) return s_diag_line;
    s_diag_dirty = 0;
    unsigned long total_load = s_diag_pairs ? (unsigned long)((double)s_diag_render_us * 4.8 / (double)s_diag_pairs) : 0;
    unsigned ld[7];
    for (int i = 0; i < 7; i++) ld[i] = (unsigned)s_part_load[i];
    snprintf(s_diag_line, sizeof s_diag_line, "NOW %u%% AVG %lu%% D%u B%u K%u C%u P%u F%u S%u PK%lu%s",
             (unsigned)s_win_load, total_load, ld[0], ld[1], ld[2], ld[3], ld[4], ld[5], ld[6], (unsigned long)s_diag_peak,
             s_diag_test ? " TONE" : "");
    snprintf(s_diag_frame, sizeof s_diag_frame, "MAX %u%% DROPS %u  DRAW %u%% COPY %u%% IDLE %u%%",
             (unsigned)s_win_max, (unsigned)s_drops, (unsigned)s_fr_pct[FR_DRAW], (unsigned)s_fr_pct[FR_COPY], (unsigned)s_fr_pct[FR_IDLE]);
    return s_diag_line;
}

/* line 0: MAX, DROPS and the frame split (made with line 1) */
const char *pt_hal_diag_frame(void)
{
    pt_hal_diag();
    return s_diag_frame;
}

/* line 2: the FPGA synth from its own registers. SY ticks per audio second (48000 expected),
 * SKIP strobes that found its FIFO empty, FIFO the buffer now and its lowest, VOL the master
 * register in percent (25 expected), CYC cycles per tick, V voices sounding. The FIFO's low
 * point is sampled on every call; the line is made once per window. */
const char *pt_hal_diag_synth(void)
{
    uint32_t smp, ov, cy, ac, fl = 0, mv = 0;
    if (!(pt_snd_synth_hw_ready && pt_snd_synth_hw_ready() && pt_snd_synth_hw_stats)) return "SYNTH ENGINE NOT LOADED";
    if (pt_snd_synth_hw_stats2) pt_snd_synth_hw_stats2(&fl, &mv);
    if (fl < s_sy_fifo_min) s_sy_fifo_min = fl;
    if (!s_sy_dirty) return s_diag_synth;
    s_sy_dirty = 0;
    pt_snd_synth_hw_stats(&smp, &ov, &cy, &ac);
    snprintf(s_diag_synth, sizeof s_diag_synth, "SY %lu SKIP %lu FIFO %lu/%lu VOL %lu%% CYC %lu V%lu",
             (unsigned long)s_sy_rate, (unsigned long)ov, (unsigned long)fl, (unsigned long)s_sy_fifo_min,
             (unsigned long)mv, (unsigned long)cy, (unsigned long)ac);
    s_sy_fifo_min = 0xFFFFFFFFu;   /* the FIFO low point is per window, like the rest */
    return s_diag_synth;
}

/* ── input ────────────────────────────────────────────────────────── */

void pt_pocket_poll(pt_buttons_t *b, pt_keyboard_t *k)
{
    of_input_state_t s;
    of_input_poll();
    of_input_state(0, &s);
    b->held     = s.buttons & 0xFFFFu;
    b->pressed  = s.buttons_pressed & 0xFFFFu;
    b->released = s.buttons_released & 0xFFFFu;

    /* L1+R1 held: hardware test tone + mixer beep (see pt_hal_diag) */
    s_diag_test = ((b->held & (OF_BTN_L1 | OF_BTN_R1)) == (OF_BTN_L1 | OF_BTN_R1));
    if (s_diag_test && !s_diag_test_prev && s_have_mixer) {
        if (!s_diag_beep) {
            s_diag_beep = (int16_t *)of_mixer_alloc_samples(4800 * sizeof(int16_t));
            if (s_diag_beep) for (int i = 0; i < 4800; i++) s_diag_beep[i] = (int16_t)(((i / 24) & 1) ? 6000 : -6000); /* 1 kHz square, 100 ms */
        }
        if (s_diag_beep) s_diag_beep_voice = of_mixer_play((const uint8_t *)s_diag_beep, 4800, 48000, 255, 255);
    }
    if (s_diag_test != s_diag_test_prev && pt_snd_synth_hw_diag) pt_snd_synth_hw_diag(s_diag_test);   /* the synth path too */
    s_diag_test_prev = s_diag_test;

    of_keyboard_state_t kb;
    of_input_keyboard_state(&kb);
    k->docked = kb.present ? 1 : 0;
    if (k->docked) {
        memcpy(k->keys, kb.keys, sizeof(k->keys));
        memcpy(k->keys_pressed, kb.keys_pressed, sizeof(k->keys_pressed));
    } else {
        memset(k->keys, 0, sizeof(k->keys));
        memset(k->keys_pressed, 0, sizeof(k->keys_pressed));
    }
}

/* ── video ────────────────────────────────────────────────────────── */

void pt_pocket_present(const uint8_t *fb, const uint16_t *pal565)
{
    uint32_t t0 = of_time_us();
    if (s_pal_dirty || memcmp(pal565, s_pal_prev, sizeof(s_pal_prev)) != 0) {
        for (int i = 0; i < 256; i++) {
            uint16_t p = pal565[i];
            uint32_t r = (p >> 11) & 31, g = (p >> 5) & 63, bl = p & 31;
            r = (r << 3) | (r >> 2);
            g = (g << 2) | (g >> 4);
            bl = (bl << 3) | (bl >> 2);
            s_pal32[i] = (r << 16) | (g << 8) | bl;
        }
        memcpy(s_pal_prev, pal565, sizeof(s_pal_prev));
        of_video_palette_bulk(s_pal32, 256);
        s_pal_dirty = 0;
    }

    uint8_t *dst = of_video_surface();
    if (s_fb_stride_ok) {
        memcpy(dst, fb, PT_W * PT_H);
    } else {
        of_video_mode_t m;
        of_video_get_mode(&m);
        int w = m.width < PT_W ? m.width : PT_W;
        int h = m.height < PT_H ? m.height : PT_H;
        for (int y = 0; y < h; y++)
            memcpy(dst + (uint32_t)y * m.stride, fb + y * PT_W, w);
    }
    of_video_flip();
    s_fr_us[FR_COPY] += of_time_us() - t0;
}

void pt_pocket_wait_frame(void)
{
    uint32_t t0 = of_time_us();
    of_video_wait_flip();
    s_fr_us[FR_IDLE] += of_time_us() - t0;
}

/* A frame that drew nothing: no copy and no flip. The loop keeps its 60 Hz pace on the display's
 * vblank counter and tops the audio ring up while it waits (the blocking wait above renders
 * nothing). Returns 0 when the counter does not run (a kernel without video_get_timing, or no
 * vblank within 20 ms): the caller then presents and waits as it always did, from then on. */
static int s_vbl_bad;
int pt_pocket_idle_frame(void)
{
    if (s_vbl_bad) return 0;
    uint32_t v0 = of_video_vblank_count(), t0 = of_time_us(), r0 = s_diag_render_us, t;
    for (;;) {
        pt_pocket_audio_pump();
        t = of_time_us();
        if (of_video_vblank_count() != v0) break;
        if (t - t0 > 20000u) { s_vbl_bad = 1; break; }
    }
    {
        uint32_t wall = t - t0, aud = s_diag_render_us - r0;
        s_fr_us[FR_IDLE] += wall > aud ? wall - aud : 0u;
    }
    return !s_vbl_bad;
}

uint32_t pt_pocket_ms(void)
{
    return of_time_ms();
}

/* ── HAL API ──────────────────────────────────────────────────────── */

uint32_t pt_hal_us(void)
{
    return of_time_us();
}

static void save_path(int slot, char *out, int n)
{
    snprintf(out, n, "%s_%d.sav", PT_SAVE_BASENAME, slot);
}

int pt_hal_save(int slot, const void *data, int len)
{
    if (slot < 0 || slot >= PT_SAVE_SLOTS || len < 0 || len > PT_SAVE_BYTES || !data)
        return -1;
    char path[32];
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
    char path[32];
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
    if (s_data_ptr[which]) { free(s_data_ptr[which]); s_data_ptr[which] = NULL; s_data_len[which] = 0; }

    char path[16];
    snprintf(path, sizeof path, "slot:%d", 4 + which);
    FILE *f = fopen(path, "rb");
    if (!f) return -2;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -3; }
    long size = ftell(f);
    if (size <= 0) { fclose(f); return -4; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -3; }
    void *buf = malloc((size_t)size);
    if (!buf) { fclose(f); return -5; }
    size_t got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (got == 0) { free(buf); return -4; }
    s_data_ptr[which] = buf;
    s_data_len[which] = (int)got;
    *ptr = buf; *len = (int)got;
    return 0;
}

int pt_hal_mix_alloc(int bytes, void **ptr)
{
    if (!ptr) return -1;
    *ptr = NULL;
    if (bytes <= 0) return -1;
    if (!s_have_mixer) { *ptr = malloc((size_t)bytes); return *ptr ? 0 : -2; }
    /* The pool the HW voice-fetch master reads; kept coherent by the OS. */
    void *p = of_mixer_alloc_samples((size_t)(bytes + 3) & ~(size_t)3);
    if (!p) return -2;
    *ptr = p;
    return 0;
}

int pt_hal_mix_play(const int16_t *pcm, int samples, int rate_hz, int vol255,
                    int pan0_255, int loop_start, int loop_end)
{
    if (!s_have_mixer || !pcm || samples <= 0 || rate_hz <= 0) return -1;
    int vl, vr;
    pt_hal_pan_to_lr(vol255, pan0_255, &vl, &vr);
    int v = of_mixer_play((const uint8_t *)pcm, (uint32_t)samples, (uint32_t)rate_hz,
                          /*priority*/ 0, vol255 < 0 ? 0 : (vol255 > 255 ? 255 : vol255));
    if (v < 0) return -1;
    of_mixer_set_vol_lr(v, vl, vr);
    if (loop_end > 0) {
        if (loop_start < 0) loop_start = 0;
        if (loop_end > samples) loop_end = samples;
        if (loop_end > loop_start)
            of_mixer_set_loop(v, loop_start, loop_end);
        else
            of_mixer_set_loop(v, -1, 0);
    } else {
        /* Slot may still carry a loop from its previous owner. */
        of_mixer_set_loop(v, -1, 0);
    }
    return v;
}

void pt_hal_mix_set(int voice, int rate_hz, int vol_l255, int vol_r255)
{
    if (!s_have_mixer || voice < 0 || voice >= OF_MIXER_MAX_VOICES) return;
    if (vol_l255 < 0) vol_l255 = 0;
    if (vol_l255 > 255) vol_l255 = 255;
    if (vol_r255 < 0) vol_r255 = 0;
    if (vol_r255 > 255) vol_r255 = 255;
    if (rate_hz > 0)
        of_mixer_set_voice(voice, rate_hz, vol_l255, vol_r255);
    else
        of_mixer_set_vol_lr(voice, vol_l255, vol_r255);
}

void pt_hal_mix_stop(int voice)
{
    if (!s_have_mixer || voice < 0 || voice >= OF_MIXER_MAX_VOICES) return;
    of_mixer_stop(voice);
}

int pt_hal_mix_active(int voice)
{
    if (!s_have_mixer || voice < 0 || voice >= OF_MIXER_MAX_VOICES) return 0;
    return of_mixer_voice_active(voice) ? 1 : 0;
}

void pt_hal_log(const char *fmt, ...)
{
    /* printf is a synchronous UART ECALL on the Pocket; harmless from the
     * main loop, never call this from pt_app_render. */
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

#endif /* !PT_HOST */
