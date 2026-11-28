/* snd_hal_stub.c: test-only software mixer and HAL stand-ins (see snd_hal_stub.h). Host only. */
#include "snd_hal_stub.h"
#include "../snd/snd_hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#define STUB_VOICES 32
#define STUB_POOL (8 * 1024 * 1024)
#define OUT_RATE 48000

typedef struct {
    int active;
    const int16_t *pcm;
    int samples;
    uint32_t rate_fp16;        /* source rate / 48000 in 16.16 */
    uint64_t pos;              /* Q16 sample position */
    int vol_l, vol_r;          /* 0..255 */
    int loop_s, loop_e;
    uint32_t age;
} stub_voice_t;

static stub_voice_t V[STUB_VOICES];
static uint32_t age_counter;
static uint8_t *pool;
static int pool_used;
static struct { void *ptr; int len; } datafile[4];
static int log_quiet;

static uint32_t rate_to_fp16(int rate_hz)
{
    if (rate_hz < 1) rate_hz = 1;
    return (uint32_t)(((uint64_t)rate_hz << 16) / OUT_RATE);
}

int pt_hal_mix_alloc(int bytes, void **ptr)
{
    if (!pool) pool = (uint8_t *)calloc(STUB_POOL, 1);
    bytes = (bytes + 15) & ~15;
    if (bytes <= 0 || pool_used + bytes > STUB_POOL) { *ptr = 0; return -1; }
    *ptr = pool + pool_used;
    pool_used += bytes;
    return 0;
}

int snd_stub_pool_used(void) { return pool_used; }

int pt_hal_mix_play(const int16_t *pcm, int samples, int rate_hz, int vol255, int pan0_255, int loop_start, int loop_end)
{
    int best = -1; uint32_t oldest = 0xFFFFFFFFu;
    if (!pcm || samples <= 0) return -1;
    for (int i = 0; i < STUB_VOICES; i++) {
        if (!V[i].active) { best = i; break; }
        if (V[i].age < oldest) { oldest = V[i].age; best = i; }
    }
    stub_voice_t *v = &V[best];
    v->active = 1; v->pcm = pcm; v->samples = samples;
    v->rate_fp16 = rate_to_fp16(rate_hz);
    v->pos = 0;
    if (vol255 < 0) vol255 = 0; if (vol255 > 255) vol255 = 255;
    if (pan0_255 < 0) pan0_255 = 0; if (pan0_255 > 255) pan0_255 = 255;
    v->vol_l = vol255 * (255 - pan0_255) / 128; if (v->vol_l > 255) v->vol_l = 255;
    v->vol_r = vol255 * pan0_255 / 128; if (v->vol_r > 255) v->vol_r = 255;
    if (loop_end > loop_start && loop_end <= samples) { v->loop_s = loop_start; v->loop_e = loop_end; }
    else { v->loop_s = v->loop_e = 0; }
    v->age = age_counter++;
    return best;
}

void pt_hal_mix_set(int voice, int rate_hz, int vol_l255, int vol_r255)
{
    if (voice < 0 || voice >= STUB_VOICES || !V[voice].active) return;
    V[voice].rate_fp16 = rate_to_fp16(rate_hz);
    V[voice].vol_l = vol_l255 < 0 ? 0 : vol_l255 > 255 ? 255 : vol_l255;
    V[voice].vol_r = vol_r255 < 0 ? 0 : vol_r255 > 255 ? 255 : vol_r255;
}

void pt_hal_mix_stop(int voice)
{
    if (voice < 0 || voice >= STUB_VOICES) return;
    V[voice].active = 0;
}

int pt_hal_mix_active(int voice)
{
    if (voice < 0 || voice >= STUB_VOICES) return 0;
    return V[voice].active;
}

int snd_stub_mix_active_count(void)
{
    int n = 0;
    for (int i = 0; i < STUB_VOICES; i++) n += V[i].active;
    return n;
}

int snd_stub_mix_voice(int voice, int *rate_hz, int *vol_l, int *vol_r)
{
    if (voice < 0 || voice >= STUB_VOICES || !V[voice].active) return 0;
    if (rate_hz) *rate_hz = (int)(((uint64_t)V[voice].rate_fp16 * OUT_RATE) >> 16);
    if (vol_l) *vol_l = V[voice].vol_l;
    if (vol_r) *vol_r = V[voice].vol_r;
    return 1;
}

void snd_stub_mix_render(int16_t *lr, int frames)
{
    for (int i = 0; i < STUB_VOICES; i++) {
        stub_voice_t *v = &V[i];
        if (!v->active) continue;
        for (int k = 0; k < frames; k++) {
            int idx = (int)(v->pos >> 16);
            if (v->loop_e > v->loop_s) {
                while (idx >= v->loop_e) { v->pos -= (uint64_t)(v->loop_e - v->loop_s) << 16; idx = (int)(v->pos >> 16); }
            } else if (idx >= v->samples - 1) {
                v->active = 0;
                break;
            }
            int i1 = idx + 1;
            if (v->loop_e > v->loop_s && i1 >= v->loop_e) i1 = v->loop_s;
            if (i1 >= v->samples) i1 = v->samples - 1;
            int fr = (int)(v->pos & 0xFFFF);
            int s = (v->pcm[idx] * (65536 - fr) + v->pcm[i1] * fr) >> 16;
            int l = lr[2 * k] + s * v->vol_l / 255;
            int r = lr[2 * k + 1] + s * v->vol_r / 255;
            lr[2 * k] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            lr[2 * k + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
            v->pos += v->rate_fp16;
        }
    }
}

int snd_stub_set_data_file(int which, const char *path)
{
    if (which < 0 || which > 3) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc((size_t)n + 16);
    if (!p) { fclose(f); return -1; }
    if (fread(p, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(p); return -1; }
    fclose(f);
    if (datafile[which].ptr) free(datafile[which].ptr);
    datafile[which].ptr = p;
    datafile[which].len = (int)n;
    return 0;
}

int pt_hal_data_file(int which, void **ptr, int *len)
{
    if (which < 0 || which > 3 || !datafile[which].ptr) { *ptr = 0; *len = 0; return -1; }
    *ptr = datafile[which].ptr;
    *len = datafile[which].len;
    return 0;
}

uint32_t pt_hal_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

void snd_stub_log_quiet(int quiet) { log_quiet = quiet; }

static uint32_t stub_queued;
void snd_stub_set_queued(uint32_t frames) { stub_queued = frames; }
uint32_t pt_hal_audio_queued(void) { return stub_queued; }

void pt_hal_log(const char *fmt, ...)
{
    if (log_quiet) return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}
