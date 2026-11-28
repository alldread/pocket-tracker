/* pt_hal_compat.h: includes the real HAL header when hal/ has landed it and
 * otherwise provides the identical contract from docs/HAL.md so trk/ and ui/
 * compile and test on their own. Never edit the real header from here. */
#ifndef PT_HAL_COMPAT_H
#define PT_HAL_COMPAT_H

#if defined(__has_include)
#  if __has_include("hal/pt_hal.h")
#    include "hal/pt_hal.h"
#    define PT_HAL_REAL 1
#  endif
#endif

#ifndef PT_HAL_REAL
#include <stdint.h>
#define PT_RATE   48000
#define PT_BLOCK  64
#define PT_W      320
#define PT_H      240
#define PT_SAVE_SLOTS 10
#define PT_SAVE_BYTES (256*1024)
typedef struct { uint32_t held, pressed, released; } pt_buttons_t;
typedef struct { int docked; uint32_t keys[8]; uint32_t keys_pressed[8]; } pt_keyboard_t;
#define PT_BTN_UP     (1u<<0)
#define PT_BTN_DOWN   (1u<<1)
#define PT_BTN_LEFT   (1u<<2)
#define PT_BTN_RIGHT  (1u<<3)
#define PT_BTN_A      (1u<<4)
#define PT_BTN_B      (1u<<5)
#define PT_BTN_X      (1u<<6)
#define PT_BTN_Y      (1u<<7)
#define PT_BTN_L1     (1u<<8)
#define PT_BTN_R1     (1u<<9)
#define PT_BTN_SELECT (1u<<14)
#define PT_BTN_START  (1u<<15)
void pt_app_init(void);
void pt_app_render(int16_t *lr, int frames);
void pt_app_tick(const pt_buttons_t *b, const pt_keyboard_t *k, uint32_t ms);
void pt_app_draw(uint8_t *fb, uint16_t *palette_rgb565);
int  pt_app_drawn(void);
uint32_t pt_hal_us(void);
int  pt_hal_save(int slot, const void *data, int len);
int  pt_hal_load(int slot, void *data, int len);
void pt_hal_log(const char *fmt, ...);
#endif /* !PT_HAL_REAL */

#endif /* PT_HAL_COMPAT_H */
