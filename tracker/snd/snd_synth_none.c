/* snd_synth_none.c: the SYNTH track kind with no synth engine behind it.
 *
 * The tracker's SYNTH kind drives a hardware voice engine in the FPGA. That engine is not part of
 * this repository, so this file gives the rest of the tracker the same calls as no-ops: the kind
 * is silent, its knob page still works, and everything else plays as usual. To add your own
 * engine, replace this file with one that implements the calls declared in pt_snd.h. */
#include <stdint.h>
#include "pt_snd.h"

#define SYNTH_KNOBS 16
static const char *knob_names[SYNTH_KNOBS] = {
    "osc1 wave", "pulse width", "hypersaw", "spread", "osc2 wave", "osc2 tune", "balance", "sub",
    "noise", "cutoff", "res", "fenv amt", "attack", "decay", "sustain", "release"
};
static const float knob_defaults[SYNTH_KNOBS] = {
    0.00f, 0.00f, 0.24f, 0.35f, 0.00f, 0.50f, 0.35f, 0.20f,
    0.00f, 0.56f, 0.30f, 0.65f, 0.05f, 0.55f, 0.70f, 0.55f
};

int  pt_snd_synth_hw_init(void) { return 0; }
int  pt_snd_synth_hw_ready(void) { return 0; }
void pt_snd_synth_hw_stats(uint32_t *samples, uint32_t *overrun, uint32_t *cycles, uint32_t *active)
{ if (samples) *samples = 0; if (overrun) *overrun = 0; if (cycles) *cycles = 0; if (active) *active = 0; }
void pt_snd_synth_hw_stats2(uint32_t *fifo, uint32_t *master_pct) { if (fifo) *fifo = 0; if (master_pct) *master_pct = 0; }
int  pt_snd_synth_hw_param_count(void) { return SYNTH_KNOBS; }
const char *pt_snd_synth_hw_param_name(int i) { return (i >= 0 && i < SYNTH_KNOBS) ? knob_names[i] : ""; }
float pt_snd_synth_hw_param_default(int i) { return (i >= 0 && i < SYNTH_KNOBS) ? knob_defaults[i] : 0.f; }
void pt_snd_synth_hw_diag(int on) { (void)on; }
void pt_snd_synth_hw_lfo(float a, float b, float c, float d) { (void)a; (void)b; (void)c; (void)d; }
void pt_snd_synth_hw_note_on(int inst, int note, int vel, int track, const float *knobs) { (void)inst; (void)note; (void)vel; (void)track; (void)knobs; }
void pt_snd_synth_hw_set_knobs(int inst, const float *knobs) { (void)inst; (void)knobs; }
void pt_snd_synth_hw_note_off(int track) { (void)track; }
void pt_snd_synth_hw_all_off(void) {}
void pt_snd_synth_hw_bend(int track, float semis) { (void)track; (void)semis; }
void pt_snd_synth_hw_set_volume(int track, float v) { (void)track; (void)v; }
void pt_snd_synth_hw_set_pan(int track, float p) { (void)track; (void)p; }
void pt_snd_synth_hw_set_wide(float w) { (void)w; }
void pt_snd_synth_hw_mute(int on) { (void)on; }
void pt_snd_synth_hw_set_duck(float g) { (void)g; }
void pt_snd_synth_hw_render_hook(int frames) { (void)frames; }
int  pt_snd_synth_hw_active(void) { return 0; }
int  pt_snd_synth_hw_latency_samples(void) { return 0; }
void pt_snd_synth_hw_host_mix(int16_t *lr, int frames) { (void)lr; (void)frames; }
