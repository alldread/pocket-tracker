/* Weak default sound stubs so trk/ links without snd/. Any strong definition
 * in snd/ wins at link time. Silence out, everything else ignored. */
#include "track_kinds.h"

#if defined(__GNUC__) || defined(__clang__)
#define PT_WEAK __attribute__((weak))
#else
#define PT_WEAK
#endif

PT_WEAK void pt_snd_note_on(int kind, int inst, int note, int vel, int track)
{ (void)kind; (void)inst; (void)note; (void)vel; (void)track; }
PT_WEAK void pt_snd_note_off(int track) { (void)track; }
PT_WEAK void pt_snd_param(int kind, int inst, int param, int value)
{ (void)kind; (void)inst; (void)param; (void)value; }
PT_WEAK void pt_snd_fx_throw(int id, int on) { (void)id; (void)on; }
PT_WEAK void pt_snd_init(void) {}
PT_WEAK void pt_snd_set_tempo(float bpm) { (void)bpm; }
PT_WEAK void pt_snd_render(int16_t *lr, int frames)
{
    int i;
    for (i = 0; i < frames * 2; i++) lr[i] = 0;
}
PT_WEAK float pt_snd_track_level(int track) { (void)track; return 0.f; }
PT_WEAK int pt_snd_master_count(void) { return PT_MK_COUNT; }
PT_WEAK const char *pt_snd_master_name(int i) { return pt_master_label(i); }
PT_WEAK float pt_snd_master_get(int i) { return pt_master_default_byte(i) / 255.f; }
PT_WEAK void pt_snd_master_set(int i, float v01) { (void)i; (void)v01; }
