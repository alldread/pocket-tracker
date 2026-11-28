/*
 * snd_hal_stub.h: a test-only software stand-in for the HAL's hardware mixer, clock, log and data
 * files, so the sound engines can be built and heard on the Mac before hal/ exists. Host only.
 */
#ifndef PT_SND_HAL_STUB_H
#define PT_SND_HAL_STUB_H

#include <stdint.h>

/* Point a data file slot at a file on disk (read whole into memory). 0 on success. */
int snd_stub_set_data_file(int which, const char *path);
/* Render the software mixer's voices and ADD them into lr (interleaved stereo), saturating. */
void snd_stub_mix_render(int16_t *lr, int frames);
int snd_stub_mix_active_count(void);
/* The voice's current rate and volumes, for the tests. Returns 0 if the voice is idle. */
int snd_stub_mix_voice(int voice, int *rate_hz, int *vol_l, int *vol_r);
int snd_stub_pool_used(void);
/* Quiet the log (default prints to stdout). */
void snd_stub_log_quiet(int quiet);
/* What pt_hal_audio_queued reports: frames rendered but not yet heard (default 0). */
void snd_stub_set_queued(uint32_t frames);

#endif
