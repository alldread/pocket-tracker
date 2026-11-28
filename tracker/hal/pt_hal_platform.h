/* src/tracker/hal/pt_hal_platform.h: HAL internal glue between main.c and the
 * two backends. The app layer (trk/ snd/ ui/) must NOT include this file.
 */
#ifndef PT_HAL_PLATFORM_H
#define PT_HAL_PLATFORM_H

#include <stdint.h>
#include "pt_hal.h"

/* Shared helpers (hal/pt_hal_common.c) */
void pt_hal_pan_to_lr(int vol255, int pan0_255, int *vol_l, int *vol_r);

#ifndef PT_HOST
/* Pocket backend (hal/pt_hal_pocket.c) */
void pt_pocket_init(void);                                   /* video, audio, mixer, input */
void pt_pocket_audio_pump(void);                             /* top the audio ring up, calls pt_app_render */
void pt_pocket_poll(pt_buttons_t *b, pt_keyboard_t *k);      /* once per frame */
void pt_pocket_present(const uint8_t *fb, const uint16_t *pal565);  /* copy shadow fb + palette, flip */
void pt_pocket_wait_frame(void);                             /* block until the flip was presented */
int  pt_pocket_idle_frame(void);                             /* nothing drawn: pump audio until the next vblank; 0 = no vblank counter */
void pt_pocket_account_draw(uint32_t us);                    /* pt_app_draw's time, for the PROJECT frame line */
uint32_t pt_pocket_ms(void);
#endif

#endif /* PT_HAL_PLATFORM_H */
