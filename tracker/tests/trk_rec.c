/* trk_rec.c: strong pt_snd_* definitions that record every call, so the
 * tests can check what the sequencer sent and exactly when. */
#ifdef PT_TRK_TEST
#include "trk/track_kinds.h"
#include "trk_test.h"

trk_ev_t trk_ev[TRK_EV_MAX];
int trk_ev_n = 0;
uint32_t trk_ev_clock = 0;
const volatile uint32_t *trk_ev_clock_src = 0;

static void rec(int type, int kind, int inst, int note, int vel, int track, int param, int value)
{
    trk_ev_t *e;
    if (trk_ev_n >= TRK_EV_MAX) return;
    e = &trk_ev[trk_ev_n++];
    e->type = type; e->kind = kind; e->inst = inst; e->note = note; e->vel = vel;
    e->track = track; e->param = param; e->value = value;
    e->sample = trk_ev_clock_src ? *trk_ev_clock_src : trk_ev_clock;
}

void pt_snd_note_on(int kind, int inst, int note, int vel, int track) { rec(EV_ON, kind, inst, note, vel, track, 0, 0); }
void pt_snd_note_off(int track) { rec(EV_OFF, 0, 0, 0, 0, track, 0, 0); }
void pt_snd_param(int kind, int inst, int param, int value) { rec(EV_PARAM, kind, inst, 0, 0, inst, param, value); }
void pt_snd_fx_throw(int id, int on) { rec(EV_THROW, 0, 0, 0, 0, 0, id, on); }
void pt_snd_render(int16_t *lr, int frames) { int i; for (i = 0; i < frames * 2; i++) lr[i] = 0; }
void pt_snd_init(void) {}
void pt_snd_set_tempo(float bpm) { (void)bpm; }
float trk_master_last[PT_MK_COUNT];   /* the last value pt_snd_master_set got per knob */
int trk_master_n = 0;                 /* how many sets in all */
void pt_snd_master_set(int i, float v01) { if (i >= 0 && i < PT_MK_COUNT) trk_master_last[i] = v01; trk_master_n++; }
float trk_fake_level[8];
float pt_snd_track_level(int track) { return (track >= 0 && track < 8) ? trk_fake_level[track] : 0.f; }

void trk_ev_reset(void) { trk_ev_n = 0; }

int trk_ev_count(int type)
{
    int i, n = 0;
    for (i = 0; i < trk_ev_n; i++) if (trk_ev[i].type == type) n++;
    return n;
}

const trk_ev_t *trk_ev_find(int type, int from)
{
    int i;
    for (i = from; i < trk_ev_n; i++) if (trk_ev[i].type == type) return &trk_ev[i];
    return 0;
}

int trk_ev_last_param(int param, int track)
{
    int i, v = -99999;
    for (i = 0; i < trk_ev_n; i++)
        if (trk_ev[i].type == EV_PARAM && trk_ev[i].param == param && trk_ev[i].track == track) v = trk_ev[i].value;
    return v;
}
#endif
