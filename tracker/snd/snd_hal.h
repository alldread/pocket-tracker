/*
 * snd_hal.h: the slice of the HAL contract (docs/HAL.md) the sound engines use.
 *
 * When hal/ has landed its real header we include it; until then the identical declarations live
 * here so snd/ compiles and tests on its own (tests/snd_hal_stub.c implements them with a small
 * software mixer). Never edit the real header from here.
 */
#ifndef PT_SND_HAL_H
#define PT_SND_HAL_H

#include <stdint.h>

#if defined(__has_include)
#  if __has_include("../hal/pt_hal.h")
#    include "../hal/pt_hal.h"
#    define PT_SND_HAL_REAL 1
#  elif __has_include("hal/pt_hal.h")
#    include "hal/pt_hal.h"
#    define PT_SND_HAL_REAL 1
#  endif
#endif

#ifndef PT_SND_HAL_REAL
#ifndef PT_RATE
#define PT_RATE 48000
#endif
#ifndef PT_BLOCK
#define PT_BLOCK 64
#endif
/* Hardware sample mixer (32 voices, 8 MB pool). pcm is 16-bit signed mono inside the pool (or any
 * SDRAM the OS can reach). loop_end > loop_start loops, otherwise one shot. Returns the voice
 * index or -1. */
int  pt_hal_mix_alloc(int bytes, void **ptr);
int  pt_hal_mix_play(const int16_t *pcm, int samples, int rate_hz, int vol255, int pan0_255, int loop_start, int loop_end);
void pt_hal_mix_set(int voice, int rate_hz, int vol_l255, int vol_r255);
void pt_hal_mix_stop(int voice);
int  pt_hal_mix_active(int voice);
/* The data files the Pocket loads with the app (at most 3). 0 on success. */
int  pt_hal_data_file(int which, void **ptr, int *len);
uint32_t pt_hal_us(void);
void pt_hal_log(const char *fmt, ...);
#endif /* !PT_SND_HAL_REAL */

#endif
