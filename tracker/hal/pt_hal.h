/* src/tracker/hal/pt_hal.h: the only header the app layer includes for hardware.
 *
 * Frozen contract. See docs/HAL.md for the rules (who implements what, timing,
 * threading, the mixer model). Do not add to this file; wrap it in your own
 * folder instead.
 */
#ifndef PT_HAL_H
#define PT_HAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PT_RATE   48000
#define PT_BLOCK  64        /* frames per pt_app_render call */
#define PT_W      320
#define PT_H      240
#define PT_SAVE_SLOTS 10
#define PT_SAVE_BYTES (256*1024)

typedef struct { uint32_t held, pressed, released; } pt_buttons_t;  /* OF_BTN_* bit layout: UP=1<<0 DOWN=1<<1 LEFT=1<<2 RIGHT=1<<3 A=1<<4 B=1<<5 X=1<<6 Y=1<<7 L1=1<<8 R1=1<<9 SELECT=1<<14 START=1<<15 */
typedef struct { int docked; uint32_t keys[8]; uint32_t keys_pressed[8]; } pt_keyboard_t; /* USB HID usage bitmaps */

/* Button bits (same values as the comment above). */
#define PT_BTN_UP      (1u << 0)
#define PT_BTN_DOWN    (1u << 1)
#define PT_BTN_LEFT    (1u << 2)
#define PT_BTN_RIGHT   (1u << 3)
#define PT_BTN_A       (1u << 4)
#define PT_BTN_B       (1u << 5)
#define PT_BTN_X       (1u << 6)
#define PT_BTN_Y       (1u << 7)
#define PT_BTN_L1      (1u << 8)
#define PT_BTN_R1      (1u << 9)
#define PT_BTN_SELECT  (1u << 14)
#define PT_BTN_START   (1u << 15)

/* Keyboard helpers: usage is a USB HID usage code (A=0x04 ... Space=0x2C). */
#define PT_KEY_DOWN(k, usage)    (((k)->keys[((usage) >> 5) & 7] >> ((usage) & 31)) & 1u)
#define PT_KEY_PRESSED(k, usage) (((k)->keys_pressed[((usage) >> 5) & 7] >> ((usage) & 31)) & 1u)

/* The app layer implements these (trk/ + snd/ own them): */
void pt_app_init(void);
void pt_app_render(int16_t *lr, int frames);           /* audio context; interleaved stereo; frames == PT_BLOCK */
void pt_app_tick(const pt_buttons_t *b, const pt_keyboard_t *k, uint32_t ms);  /* 60 Hz, main loop */
void pt_app_draw(uint8_t *fb, uint16_t *palette_rgb565);   /* 320x240 indexed, 256-entry palette */
int  pt_app_drawn(void);   /* optional: 0 when the last pt_app_draw left fb untouched (the HAL then skips the present) */

/* The HAL provides these: */
uint32_t pt_hal_us(void);
int  pt_hal_save(int slot, const void *data, int len);   /* 0 ok */
int  pt_hal_load(int slot, void *data, int len);         /* bytes read or <0 */
int  pt_hal_data_file(int which, void **ptr, int *len);  /* data slots 4..6 mapped in instance.json, read whole file */

/* Hardware sample mixer (32 voices). On host: software mixer mixed into pt_app_render's output by the HAL after the app's own audio. */
int  pt_hal_mix_alloc(int bytes, void **ptr);           /* sample pool memory */
int  pt_hal_mix_play(const int16_t *pcm, int samples, int rate_hz, int vol255, int pan0_255, int loop_start, int loop_end); /* loop_end<=0: one shot; returns voice or -1 */
void pt_hal_mix_set(int voice, int rate_hz, int vol_l255, int vol_r255);
void pt_hal_mix_stop(int voice);
int  pt_hal_mix_active(int voice);
void pt_hal_log(const char *fmt, ...);                   /* UART/console on Pocket, stderr on host */
uint32_t pt_hal_audio_queued(void);                      /* stereo frames rendered but not yet heard (0 on host; PT_AHEAD=N models the Pocket) */
const char *pt_hal_diag(void);                          /* one line of hardware diagnostics for the PROJECT view ("" on host) */

#ifdef __cplusplus
}
#endif

#endif /* PT_HAL_H */
