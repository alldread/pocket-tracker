/* src/tracker/main.c: Pocket entry point for PT_APP_NAME (name set in the Makefile).
 *
 * Loop (60 Hz, paced by the display flip):
 *   pump audio (calls pt_app_render until the ring is topped up)
 *   poll pad + docked keyboard
 *   pt_app_tick
 *   pt_app_draw into the shadow framebuffer
 *   present (palette + framebuffer + flip), wait for the flip; or, when the app drew nothing
 *   (pt_app_drawn() == 0), no copy and no flip: pump audio until the next vblank instead
 *
 * The host build (clang, -DPT_HOST) compiles this file too but skips main():
 * the host entry point lives in hal/pt_hal_host.c.
 *
 * PT_PLACEHOLDER: a built-in stand-in app (test tone, coloured grid, mixer
 * blip) so the binary is provable before trk/ snd/ ui/ land. The Makefile
 * defines it automatically while those folders hold no .c files; its
 * functions are weak so a real definition always wins if both are present.
 */
#include <string.h>
#include "hal/pt_hal.h"
#include "hal/pt_hal_platform.h"

#ifndef PT_HOST

static uint8_t  s_fb[PT_W * PT_H];
static uint16_t s_pal[256];

int main(void)
{
    pt_pocket_init();
    pt_hal_log("[pt] %s starting", PT_APP_NAME);

    memset(s_fb, 0, sizeof s_fb);
    memset(s_pal, 0, sizeof s_pal);

    pt_app_init();
    pt_pocket_audio_pump();           /* prefill before the first frame */

    pt_buttons_t  b;
    pt_keyboard_t k;
    for (;;) {
        pt_pocket_audio_pump();
        pt_pocket_poll(&b, &k);
        pt_app_tick(&b, &k, pt_pocket_ms());
        {
            uint32_t t0 = pt_hal_us();
            pt_app_draw(s_fb, s_pal);
            pt_pocket_account_draw(pt_hal_us() - t0);
        }
        pt_pocket_audio_pump();
        /* a frame that changed nothing skips the 76.8 KB copy and the flip (2026-10-21) */
        if (!pt_app_drawn() && pt_pocket_idle_frame()) continue;
        pt_pocket_present(s_fb, s_pal);
        pt_pocket_wait_frame();
    }
    return 0;
}

/* The app reports whether its last pt_app_draw touched the framebuffer (trk/app.c); an app
 * without it is presented every frame. */
__attribute__((weak)) int pt_app_drawn(void) { return 1; }

#endif /* !PT_HOST */

/* ── placeholder app ──────────────────────────────────────────────── */
#ifdef PT_PLACEHOLDER

#define PH_WEAK __attribute__((weak))

/* 256-entry quarter-free sine, int16, generated at init without libm. */
static int16_t ph_sine[256];
static uint32_t ph_phase, ph_step;          /* 32-bit phase accumulator */
static volatile int ph_tone_on = 1;
static volatile int ph_note = 0;            /* semitone offset 0..11, set by tick */
static int ph_cx = 4, ph_cy = 3;            /* grid cursor */
static int16_t *ph_blip;                    /* 1 kHz click in mixer pool */
static int ph_blip_len;
static uint32_t ph_frame;
static int ph_last_voice = -1;

/* 440 Hz * 2^(n/12) as a 32-bit phase step at 48 kHz, n = 0..11 */
static const uint32_t ph_steps[12] = {
    39370534u, 41711792u, 44192289u, 46820293u, 49604589u, 52554467u,
    55679770u, 58990893u, 62498880u, 66215489u, 70153082u, 74324920u
};

static void ph_build_tables(void)
{
    /* Bhaskara I approximation is overkill; a simple parabola pair gives a
     * clean enough sine for a test tone and keeps libm out. */
    for (int i = 0; i < 256; i++) {
        int x = i < 128 ? i : i - 128;            /* 0..127 */
        int v = (x * (128 - x)) >> 2;             /* 0..1024 parabola */
        v = v * 31;                               /* 0..31744 */
        ph_sine[i] = (int16_t)(i < 128 ? v : -v);
    }
    ph_step = ph_steps[0];
}

PH_WEAK void pt_app_init(void)
{
    ph_build_tables();
    ph_blip_len = 2400;                           /* 50 ms at 48 kHz */
    void *mem = NULL;
    if (pt_hal_mix_alloc(ph_blip_len * 2, &mem) == 0 && mem) {
        ph_blip = (int16_t *)mem;
        for (int i = 0; i < ph_blip_len; i++) {
            int env = (ph_blip_len - i) * 20000 / ph_blip_len;
            ph_blip[i] = (int16_t)(((i / 24) & 1) ? env : -env);   /* 1 kHz square */
        }
    }
    pt_hal_log("[pt] placeholder app: d-pad moves the cursor, A blips, START toggles the tone");
}

PH_WEAK void pt_app_render(int16_t *lr, int frames)
{
    uint32_t step = ph_steps[ph_note];
    int on = ph_tone_on;
    for (int i = 0; i < frames; i++) {
        int16_t s = on ? (int16_t)(ph_sine[ph_phase >> 24] / 4) : 0;
        ph_phase += step;
        lr[2 * i] = s;
        lr[2 * i + 1] = s;
    }
}

PH_WEAK void pt_app_tick(const pt_buttons_t *b, const pt_keyboard_t *k, uint32_t ms)
{
    (void)k; (void)ms;
    if (b->pressed & PT_BTN_LEFT)  ph_cx = (ph_cx + 15) % 16;
    if (b->pressed & PT_BTN_RIGHT) ph_cx = (ph_cx + 1) % 16;
    if (b->pressed & PT_BTN_UP)    ph_cy = (ph_cy + 11) % 12;
    if (b->pressed & PT_BTN_DOWN)  ph_cy = (ph_cy + 1) % 12;
    if (b->pressed & PT_BTN_START) ph_tone_on = !ph_tone_on;
    ph_note = ph_cx % 12;
    if (b->pressed & PT_BTN_A && ph_blip) {
        ph_last_voice = pt_hal_mix_play(ph_blip, ph_blip_len, 48000, 200,
                                        ph_cx * 255 / 15, 0, 0);
    }
    if (b->pressed & PT_BTN_B && ph_last_voice >= 0)
        pt_hal_mix_stop(ph_last_voice);
    ph_frame++;
}

PH_WEAK void pt_app_draw(uint8_t *fb, uint16_t *pal)
{
    /* Palette: 0 black, 1 white, 2..193 a 16x12 colour grid, 200 cursor */
    pal[0] = 0x0000;
    pal[1] = 0xFFFF;
    for (int cy = 0; cy < 12; cy++)
        for (int cx = 0; cx < 16; cx++) {
            int r = cx * 31 / 15;
            int g = cy * 63 / 11;
            int bl = ((cx + cy + (ph_frame >> 4)) & 15) * 31 / 15;
            pal[2 + cy * 16 + cx] = (uint16_t)((r << 11) | (g << 5) | bl);
        }
    pal[200] = ph_tone_on ? 0xFFE0 : 0x8410;      /* yellow when the tone is on */

    /* 16x12 cells of 20x20 px, 1 px gutter, 1 px white frame on the cursor */
    for (int y = 0; y < PT_H; y++) {
        int cy = y / 20, iy = y % 20;
        uint8_t *row = fb + y * PT_W;
        for (int x = 0; x < PT_W; x++) {
            int cx = x / 20, ix = x % 20;
            uint8_t c = (uint8_t)(2 + cy * 16 + cx);
            if (ix == 0 || iy == 0) c = 0;
            if (cx == ph_cx && cy == ph_cy) {
                if (ix <= 1 || iy <= 1 || ix == 19 || iy == 19) c = 200;
            }
            row[x] = c;
        }
    }
    /* Progress bar along the top: one white pixel per frame, wraps */
    int px = (int)(ph_frame % PT_W);
    for (int x = 0; x <= px; x++) fb[x] = 1;
}

#endif /* PT_PLACEHOLDER */
