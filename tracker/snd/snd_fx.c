/* snd_fx.c: the throws and the limiter. Design in snd_fx.h. */
#include "snd_fx.h"

void fx_init(fx_t *f)
{
    memset(f, 0, sizeof *f);
    f->tape_rate = 1.f;
    f->tempo = 120.f;
    f->stut_div = 16;
    f->lim_rel = 1.f - expf(-1.f / (0.150f * SR_F));
    hp1_set(&f->spread_hp, 1500.f);
    f->drive_g = 1.f; f->drive_out = 1.f;
    f->lim_gain_min = 1.f;
    f->filt_hz_set = 18000.f;
    svf_init(&f->fl, 18000.f, 0.55f);
    svf_init(&f->fr, 18000.f, 0.55f);
    f->lc_hz_set = 20.f;
    svf_init(&f->lcl, 20.f, FX_LC_RES);
    svf_init(&f->lcr, 20.f, FX_LC_RES);
    f->hc_hz_set = 20000.f;
    svf_init(&f->hcl, 20000.f, FX_HC_RES);
    svf_init(&f->hcr, 20000.f, FX_HC_RES);
    f->dly_lp_c = 1.f - expf(-TWO_PI * 4000.f / SR_F);
    f->comp_gain = f->comp_gain_min = f->comp_red = f->comp_makeup_g = 1.f;
    f->comp_env_db = -120.f;
    f->comp_att_k = -1.44269504f / (0.010f * SR_F);
    f->comp_rel_k = -1.44269504f / (0.120f * SR_F);
    f->tone_k[0] = tanf(PI_F * 200.f / SR_F);
    f->tone_k[1] = tanf(PI_F * 4000.f / SR_F);
    f->tone_k[2] = tanf(PI_F * 8000.f / SR_F);
    for (int s = 0; s < 3; s++) { f->tone_b0[s] = 1.f; f->tone_b1[s] = f->tone_a1[s] = (f->tone_k[s] - 1.f) / (1.f + f->tone_k[s]); }
}

/* ---- GLUE and the tone, set when a knob moves (libm is fine here, never per block) ---- */
#define COMP_KNEE 6.f           /* dB, soft knee width */
#define COMP_RATIO 3.f
/* gain reduction in dB for a level `over` dB above the threshold (negative or zero) */
static float comp_gr_db(float over)
{
    const float slope = 1.f / COMP_RATIO - 1.f;
    if (over <= -0.5f * COMP_KNEE) return 0.f;
    if (over < 0.5f * COMP_KNEE) { float t = over + 0.5f * COMP_KNEE; return slope * t * t / (2.f * COMP_KNEE); }
    return slope * over;
}

void fx_set_glue(fx_t *f, float v01)
{
    v01 = clampf(v01, 0.f, 1.f);
    f->comp_on = v01 > 0.f;
    /* the threshold law: -6 dBFS RMS just above 0, -24 at 1, -13.2 at the shipped 0x66 (0.4). The
     * CPU stream (drums, bass, keys, before OUT_TRIM) sits around -14 dBFS RMS in a drop, so the
     * shipped setting works the knee: a dB or two of glue, more as the knob goes up */
    f->comp_thr_db = -6.f - 18.f * v01;
    f->comp_makeup_db = -comp_gr_db(-14.f - f->comp_thr_db);
    f->comp_makeup_g = exp2f(f->comp_makeup_db * (1.f / 6.0206f));     /* once per knob move, never per block */
    if (!f->comp_on) { f->comp_env_db = -120.f; f->comp_gain = f->comp_gain_min = f->comp_red = 1.f; }
}

/* a first order shelf by the bilinear transform of (s + G wc) / (s + wc) (low: DC gain G) or
 * (G s + wc) / (s + wc) (high: gain G at the top), K = tan(pi fc / fs): the gain is sqrt(G) at the
 * corner and G two octaves past it, the same curve for a boost and a cut */
static void shelf(fx_t *f, int s, float g_db, int high)
{
    float G = db2lin(g_db), K = f->tone_k[s], d = 1.f / (1.f + K);
    f->tone_a1[s] = (K - 1.f) * d;
    if (high) { f->tone_b0[s] = (G + K) * d; f->tone_b1[s] = (K - G) * d; }
    else      { f->tone_b0[s] = (1.f + G * K) * d; f->tone_b1[s] = (G * K - 1.f) * d; }
}

void fx_set_spread(fx_t *f, float v01)
{
    v01 = clampf(v01, 0.f, 1.f);
    f->spread_w = 0.7f * v01;
    f->spread_on = v01 > 0.002f;
    if (!f->spread_on) { f->spread_hp.y = f->spread_hp.xl = 0.f; }
}

void fx_set_drive(fx_t *f, float v01)
{
    v01 = clampf(v01, 0.f, 1.f);
    f->drive_g = 1.f + 2.5f * v01;
    f->drive_out = 1.f / sqrtf(f->drive_g);      /* once per knob move */
    f->drive_on = v01 > 0.002f;
}

/* SPREAD: see snd_fx.h. The delayed copy is the mid's highs 9 ms (432 frames) back */
#define FX_SPREAD_DELAY 432
static void spread_block(fx_t *f, float *l, float *r, int n)
{
    if (!f->spread_on) return;
    hp1_t hp = f->spread_hp;
    float w = f->spread_w;
    int wi = f->spread_wi;
    for (int i = 0; i < n; i++) {
        float m = 0.5f * (l[i] + r[i]), s = 0.5f * (l[i] - r[i]);
        float d = f->spread_ring[(wi - FX_SPREAD_DELAY) & 511];
        f->spread_ring[wi] = hp1_tick(&hp, m);
        wi = (wi + 1) & 511;
        s += w * d;
        l[i] = m + s; r[i] = m - s;
    }
    f->spread_hp = hp; f->spread_wi = wi;
}

static void drive_block(fx_t *f, float *l, float *r, int n)
{
    if (!f->drive_on) return;
    float g = f->drive_g, o = f->drive_out;
    for (int i = 0; i < n; i++) {
        l[i] = fast_sat(l[i] * g) * o;
        r[i] = fast_sat(r[i] * g) * o;
    }
}

void spread_block_test(fx_t *f, float *l, float *r, int n) { spread_block(f, l, r, n); }
void drive_block_test(fx_t *f, float *l, float *r, int n) { drive_block(f, l, r, n); }

void fx_set_tone(fx_t *f, float tilt01, float air01)
{
    float t = (clampf(tilt01, 0.f, 1.f) - 0.5f) * 2.f;      /* -1 .. 1 */
    if (fabsf(t) < 0.01f) t = 0.f;                            /* the byte 0x80 is flat (128/255 is not quite 0.5) */
    float air = clampf(air01, 0.f, 1.f);
    shelf(f, 0, -6.f * t, 0);                                 /* lows down as the highs come up */
    shelf(f, 1, 6.f * t, 1);
    shelf(f, 2, 6.f * air, 1);
    f->tone_on = t != 0.f || air > 0.f;
    if (!f->tone_on) memset(f->tone_l, 0, sizeof f->tone_l), memset(f->tone_r, 0, sizeof f->tone_r);
}

void fx_set_tempo(fx_t *f, float bpm) { f->tempo = clampf(bpm, 40.f, 300.f); }
void fx_set_stutter_div(fx_t *f, int div) { f->stut_div = (div == 4 || div == 8 || div == 16 || div == 32) ? div : 16; }
float fx_tape_rate(const fx_t *f) { return f->tape_state ? f->tape_rate : 1.f; }
float fx_wash(const fx_t *f) { return f->wash; }
int fx_active(const fx_t *f, int id) { return (id >= 0 && id < PT_FX_THROW_COUNT) ? f->on[id] : 0; }
int fx_delay_len(const fx_t *f) { return f->dly_len; }

static int stutter_len(const fx_t *f)
{
    float beats = 4.f / (float)f->stut_div;                 /* a 1/16 is a quarter of a beat */
    int len = (int)(60.f / f->tempo * beats * SR_F + 0.5f);
    if (len < 256) len = 256;
    if (len > FX_STUT_RING) len = FX_STUT_RING;
    return len;
}

/* a dotted 1/8 at the tempo; a plain 1/8 when that does not fit the ring (below 66 bpm) */
static int delay_len(const fx_t *f)
{
    float beat = 60.f / f->tempo * SR_F;
    int len = (int)(beat * 0.75f + 0.5f);
    if (len > FX_DLY_RING) len = (int)(beat * 0.5f + 0.5f);
    if (len > FX_DLY_RING) len = FX_DLY_RING;
    if (len < 256) len = 256;
    return len;
}

void fx_throw(fx_t *f, int id, int on)
{
    if (id < 0 || id >= PT_FX_THROW_COUNT) return;
    on = on != 0;
    if (f->on[id] == on) return;
    f->on[id] = on;
    switch (id) {
    case PT_FX_DELAY_THROW:
        if (on && !f->dly_active) {
            /* a fresh start: the ring may hold an old tail, so reads stay silent until dly_len
             * frames have been written (no 64 KB memset in the audio context) */
            f->dly_len = delay_len(f);
            f->dly_fill = 0;
            f->dly_lp = 0.f;
            f->dly_active = 1;
        }
        /* re-thrown while the tail still rings: keep the ring and its length (a length change
         * would jump the read head) and just open the send again */
        f->dly_quiet = 0;
        break;
    case PT_FX_TAPE_STOP:
        if (on) {
            if (f->tape_state == 0) { f->tape_rate = 1.f; f->tape_r = f->tape_w << 16; }
            f->tape_state = 1;
        } else if (f->tape_state) {
            if (f->tape_state == 2 || f->tape_rate < 0.5f) {
                /* back to live from just behind the write head, spinning up from half speed */
                f->tape_r = ((f->tape_w - 4u) & FX_TAPE_MASK) << 16;
                f->tape_rate = 0.5f;
            }
            f->tape_state = 3;
        }
        break;
    case PT_FX_STUTTER:
        if (on) { f->stut_len = stutter_len(f); f->stut_fill = 0; f->stut_pos = 0; }
        break;
    default:
        break;
    }
}

/* ---- the stutter: capture the first slice, then repeat it. Fades at both ends of the slice. ---- */
static inline float stut_window(int pos, int len)
{
    if (pos < FX_STUT_FADE) return (float)pos / (float)FX_STUT_FADE;
    if (pos >= len - FX_STUT_FADE) return (float)(len - pos) / (float)FX_STUT_FADE;
    return 1.f;
}

static void stutter_block(fx_t *f, float *l, float *r, int n)
{
    const float mix_step = 1.f / 256.f;
    for (int i = 0; i < n; i++) {
        float sl = l[i], sr = r[i];
        if (f->on[PT_FX_STUTTER]) {
            if (f->stut_fill < f->stut_len) {
                f->stut_l[f->stut_fill] = f2s16(l[i]);
                f->stut_r[f->stut_fill] = f2s16(r[i]);
                f->stut_fill++;
                /* the first slice plays live; the window shapes it like every repeat */
                float w = stut_window(f->stut_fill - 1, f->stut_len);
                sl *= w; sr *= w;
            } else {
                float w = stut_window(f->stut_pos, f->stut_len);
                sl = (float)f->stut_l[f->stut_pos] * (1.f / 32768.f) * w;
                sr = (float)f->stut_r[f->stut_pos] * (1.f / 32768.f) * w;
                if (++f->stut_pos >= f->stut_len) f->stut_pos = 0;
            }
            if (f->stut_mix < 1.f) { f->stut_mix += mix_step; if (f->stut_mix > 1.f) f->stut_mix = 1.f; }
        } else {
            if (f->stut_mix <= 0.f) return;        /* nothing left to blend out */
            f->stut_mix -= mix_step; if (f->stut_mix < 0.f) f->stut_mix = 0.f;
            /* while fading out keep repeating the slice so the tail is continuous */
            if (f->stut_fill >= f->stut_len && f->stut_len > 0) {
                float w = stut_window(f->stut_pos, f->stut_len);
                sl = (float)f->stut_l[f->stut_pos] * (1.f / 32768.f) * w;
                sr = (float)f->stut_r[f->stut_pos] * (1.f / 32768.f) * w;
                if (++f->stut_pos >= f->stut_len) f->stut_pos = 0;
            }
        }
        float m = f->stut_mix;
        l[i] = l[i] * (1.f - m) + sl * m;
        r[i] = r[i] * (1.f - m) + sr * m;
    }
}

/* ---- the filter sweep ---- */
static void filter_block(fx_t *f, float *l, float *r, int n)
{
    const float up = 1.f / (2.5f * SR_F), down = 1.f / (0.6f * SR_F);
    if (!f->on[PT_FX_FILTER_SWEEP] && f->filt_pos <= 0.f) return;
    /* move the sweep position for this block, then one coefficient set for the block */
    if (f->on[PT_FX_FILTER_SWEEP]) { f->filt_pos += up * (float)n; if (f->filt_pos > 1.f) f->filt_pos = 1.f; }
    else { f->filt_pos -= down * (float)n; if (f->filt_pos < 0.f) f->filt_pos = 0.f; }
    float hz = 18000.f * powf(150.f / 18000.f, f->filt_pos);
    if (hz != f->filt_hz_set) {
        f->filt_hz_set = hz;
        float res = 0.2f + 0.45f * f->filt_pos;
        svf_set(&f->fl, hz, res);
        svf_set(&f->fr, hz, res);
    }
    /* blend the filtered signal in over the first part of the sweep so the switch-on is seamless */
    float wet = f->filt_pos < 0.02f ? f->filt_pos * 50.f : 1.f;
    for (int i = 0; i < n; i++) {
        float yl = svf_tick(&f->fl, l[i], 0, 0), yr = svf_tick(&f->fr, r[i], 0, 0);
        l[i] += (yl - l[i]) * wet;
        r[i] += (yr - r[i]) * wet;
    }
}

/* ---- the low cut: a high pass that sweeps up while held, 20 Hz -> 400 Hz in 1 s, back in 0.5 s ---- */
static void lowcut_block(fx_t *f, float *l, float *r, int n)
{
    const float up = 1.f / (1.0f * SR_F), down = 1.f / (0.5f * SR_F);
    if (!f->on[PT_FX_LOW_CUT] && f->lc_pos <= 0.f) return;
    if (f->on[PT_FX_LOW_CUT]) { f->lc_pos += up * (float)n; if (f->lc_pos > 1.f) f->lc_pos = 1.f; }
    else { f->lc_pos -= down * (float)n; if (f->lc_pos < 0.f) f->lc_pos = 0.f; }
    /* one coefficient set per block (a powf per 64 frames, never per sample) */
    float hz = 20.f * powf(400.f / 20.f, f->lc_pos);
    if (hz != f->lc_hz_set) { f->lc_hz_set = hz; svf_set(&f->lcl, hz, FX_LC_RES); svf_set(&f->lcr, hz, FX_LC_RES); }
    /* blend the filtered signal in over the first 10 % of the sweep (100 ms, the cutoff only moves
     * 20 -> 27 Hz meanwhile): a cold SVF at 20 Hz settles with a 20 Hz wobble (11 ms time constant,
     * measured 0.15 of full scale on a 100 Hz tone) that a 20 ms blend let through as a thump */
    float wet = f->lc_pos < 0.1f ? f->lc_pos * 10.f : 1.f;
    svf_t a = f->lcl, b = f->lcr;    /* locals in the loop, written back after */
    for (int i = 0; i < n; i++) {
        float hl, hr;
        svf_tick(&a, l[i], &hl, 0);
        svf_tick(&b, r[i], &hr, 0);
        l[i] += (hl - l[i]) * wet;
        r[i] += (hr - r[i]) * wet;
    }
    f->lcl = a; f->lcr = b;
}

/* ---- the high cut: a low pass that sweeps down while held, 20 kHz -> 500 Hz in 1 s, back in 0.4 s ---- */
static void highcut_block(fx_t *f, float *l, float *r, int n)
{
    const float down = 1.f / (1.0f * SR_F), up = 1.f / (0.4f * SR_F);
    if (!f->on[PT_FX_HIGH_CUT] && f->hc_pos <= 0.f) return;
    if (f->on[PT_FX_HIGH_CUT]) { f->hc_pos += down * (float)n; if (f->hc_pos > 1.f) f->hc_pos = 1.f; }
    else { f->hc_pos -= up * (float)n; if (f->hc_pos < 0.f) f->hc_pos = 0.f; }
    float hz = 20000.f * powf(500.f / 20000.f, f->hc_pos);
    if (hz != f->hc_hz_set) { f->hc_hz_set = hz; svf_set(&f->hcl, hz, FX_HC_RES); svf_set(&f->hcr, hz, FX_HC_RES); }
    float wet = f->hc_pos < 0.02f ? f->hc_pos * 50.f : 1.f;
    svf_t a = f->hcl, b = f->hcr;
    for (int i = 0; i < n; i++) {
        float yl = svf_tick(&a, l[i], 0, 0), yr = svf_tick(&b, r[i], 0, 0);
        l[i] += (yl - l[i]) * wet;
        r[i] += (yr - r[i]) * wet;
    }
    f->hcl = a; f->hcr = b;
}

/* ---- the delay throw: a mono tempo synced feedback delay, fed while held, ringing on after ----
 * The ring is touched only while the delay is live (held, or a tail still ringing); idle it costs one
 * compare. The ring is never cleared: after a throw goes on, reads are silence until dly_len frames
 * have been written, which is the same thing without the 64 KB memset. */
static void delay_block(fx_t *f, float *l, float *r, int n)
{
    const float send_step = 1.f / 256.f;             /* 5 ms open / close */
    if (!f->dly_active) return;
    int on = f->on[PT_FX_DELAY_THROW];
    int16_t *ring = f->dly_ring;
    const uint32_t len = (uint32_t)f->dly_len;
    uint32_t w = f->dly_w, fill = f->dly_fill;
    float send = f->dly_send, lp = f->dly_lp;
    const float lpc = f->dly_lp_c;
    int pk = 0;
    for (int i = 0; i < n; i++) {
        if (on) { if (send < 1.f) { send += send_step; if (send > 1.f) send = 1.f; } }
        else if (send > 0.f) { send -= send_step; if (send < 0.f) send = 0.f; }
        int16_t dq = fill >= len ? ring[(w - len) & FX_DLY_MASK] : 0;
        int a = dq < 0 ? -dq : dq; if (a > pk) pk = a;
        float d = (float)dq * (1.f / 32768.f);
        lp += lpc * (d - lp);                        /* the repeats darken */
        float x = (l[i] + r[i]) * (0.5f * send) + lp * FX_DLY_FB;
        ring[w] = f2s16(x);
        w = (w + 1) & FX_DLY_MASK;
        if (fill < len) fill++;
        d *= FX_DLY_WET;
        l[i] += d; r[i] += d;
    }
    f->dly_w = w; f->dly_fill = fill; f->dly_send = send; f->dly_lp = lp;
    /* the tail is over once a whole delay length has read back as (near) silence with the send shut */
    if (!on && send <= 0.f) {
        if (pk < 2) f->dly_quiet += n; else f->dly_quiet = 0;
        if (f->dly_quiet >= f->dly_len) { f->dly_active = 0; f->dly_quiet = 0; f->dly_fill = 0; }
    }
}

/* ---- the tape stop ---- */
static void tape_block(fx_t *f, float *l, float *r, int n)
{
    const float slow = 1.f / (1.2f * SR_F), up = 1.f / (0.25f * SR_F);
    /* idle: write nothing. The read head starts at the write head when the throw goes on, so
     * no history is needed, and streaming 384 KB/s into the 512 KB ring evicted the plate and
     * everything else from the 128 KB D$ on the Pocket (measured: the fx section cost as much
     * as the bass while every throw was off) */
    if (!f->tape_state) return;
    for (int i = 0; i < n; i++) {
        f->tape_l[f->tape_w] = l[i];
        f->tape_r_buf[f->tape_w] = r[i];
        f->tape_w = (f->tape_w + 1) & FX_TAPE_MASK;
        if (!f->tape_state) continue;
        if (f->tape_state == 1) {
            f->tape_rate -= slow;
            if (f->tape_rate <= 0.f) { f->tape_rate = 0.f; f->tape_state = 2; }
        } else if (f->tape_state == 3) {
            f->tape_rate += up;
            if (f->tape_rate >= 1.f) { f->tape_rate = 1.f; f->tape_state = 0; continue; }   /* live again */
        }
        if (f->tape_state == 2) { l[i] = 0.f; r[i] = 0.f; continue; }
        /* how far behind the write head the read head is, in frames */
        uint32_t ri = f->tape_r >> 16;
        uint32_t lag = (f->tape_w - ri) & FX_TAPE_MASK;
        if (lag < 2 || lag > FX_TAPE_RING - 2) { l[i] = 0.f; r[i] = 0.f; continue; }
        float fr = (float)(f->tape_r & 0xFFFF) * (1.f / 65536.f);
        uint32_t i0 = ri & FX_TAPE_MASK, i1 = (ri + 1) & FX_TAPE_MASK;
        float gl = f->tape_l[i0] + (f->tape_l[i1] - f->tape_l[i0]) * fr;
        float gr = f->tape_r_buf[i0] + (f->tape_r_buf[i1] - f->tape_r_buf[i0]) * fr;
        /* the last few percent of speed fade out: a stopped tape is silent */
        float g = f->tape_rate < 0.05f ? f->tape_rate * 20.f : 1.f;
        l[i] = gl * g; r[i] = gr * g;
        f->tape_r += (uint32_t)(f->tape_rate * 65536.f);
    }
}

/* ---- TILT and AIR: three first order shelves in cascade per channel, each y = b0 x + b1 x1 - a1 y1
 * where the next shelf's x1 is this one's y1, so a channel keeps four states. 15 flops a channel. ---- */
static void tone_block(fx_t *f, float *l, float *r, int n)
{
    if (!f->tone_on) return;
    const float b00 = f->tone_b0[0], b10 = f->tone_b1[0], a10 = f->tone_a1[0];
    const float b01 = f->tone_b0[1], b11 = f->tone_b1[1], a11 = f->tone_a1[1];
    const float b02 = f->tone_b0[2], b12 = f->tone_b1[2], a12 = f->tone_a1[2];
    float lx = f->tone_l[0], l1 = f->tone_l[1], l2 = f->tone_l[2], l3 = f->tone_l[3];
    float rx = f->tone_r[0], r1 = f->tone_r[1], r2 = f->tone_r[2], r3 = f->tone_r[3];
    /* left and right interleaved: two independent chains for the in order FPU (the serial
     * version stalled on every multiply's latency and cost about twice this, 2026-10-21) */
    for (int i = 0; i < n; i++) {
        float xl = l[i], xr = r[i];
        float yl1 = b00 * xl + b10 * lx - a10 * l1, yr1 = b00 * xr + b10 * rx - a10 * r1;
        float yl2 = b01 * yl1 + b11 * l1 - a11 * l2, yr2 = b01 * yr1 + b11 * r1 - a11 * r2;
        float yl3 = b02 * yl2 + b12 * l2 - a12 * l3, yr3 = b02 * yr2 + b12 * r2 - a12 * r3;
        lx = xl; l1 = yl1; l2 = yl2; l3 = yl3; l[i] = yl3;
        rx = xr; r1 = yr1; r2 = yr2; r3 = yr3; r[i] = yr3;
    }
    f->tone_l[0] = lx; f->tone_l[1] = l1; f->tone_l[2] = l2; f->tone_l[3] = l3;
    f->tone_r[0] = rx; f->tone_r[1] = r1; f->tone_r[2] = r2; f->tone_r[3] = r3;
}

/* ---- GLUE: the bus compressor. One RMS, one log, one envelope step and one gain per block (the
 * block is 1.3 ms, well under the 10 ms attack), the gain ramped across the block. The RMS is
 * summed by the drive pass (below) and the ramp is applied by the limiter's peak scan: this only
 * turns the sum into the block's gain. ---- */
static void comp_gain(fx_t *f, float ss, int n, float *g0, float *dg)
{
    *g0 = f->comp_gain;
    if (!f->comp_on) { *dg = 0.f; return; }        /* comp_gain is 1 while off (fx_set_glue) */
    float ms = ss / (float)(2 * n);
    float level = 3.01029996f * fast_log2f(ms);                     /* 10 log10 of the mean square */
    if (level < -120.f) level = -120.f;
    float k = level > f->comp_env_db ? f->comp_att_k : f->comp_rel_k;
    f->comp_env_db += (1.f - fast_exp2f(k * (float)n)) * (level - f->comp_env_db);
    /* the reduction alone is what the meter tracks: with the makeup folded in it would under read */
    float g_red = fast_exp2f(comp_gr_db(f->comp_env_db - f->comp_thr_db) * (1.f / 6.0206f));
    float g1 = g_red * f->comp_makeup_g;
    *dg = (g1 - *g0) / (float)n;
    f->comp_gain_min = g_red < f->comp_red ? g_red : f->comp_red;
    f->comp_red = g_red;
    f->comp_gain = g1;
}

/* ---- the limiter: block peak, one envelope step and one gain per block (a 64 frame block is
 * 1.3 ms, well inside the old per sample release of 150 ms, and it costs a fifth of the per sample
 * version). The peak comes from the glue pass; this returns the gain to apply. ---- */
static float limiter_gain(fx_t *f, float pk, int n)
{
    if (pk > f->lim_env) f->lim_env = pk;                                   /* instant attack */
    else f->lim_env += (pk - f->lim_env) * (f->lim_rel * (float)n);          /* release per block */
    float g = f->lim_env > FX_LIMIT ? FX_LIMIT / f->lim_env : 1.f;
    f->lim_gain_min = g;
    f->lim_block_peak = pk * g;
    return g;
}

/* The master bus in three passes over L/R instead of seven (2026-10-21, the fx section was 14% of
 * the Pocket's CPU in the snare roll with every throw off): the level and the DRIVE soft clip with
 * the GLUE's RMS sum, the GLUE ramp with the limiter's peak scan, the limiter's gain with the int16
 * output. Every sample sees the same operations in the same order as the separate passes did, so
 * the output is bit for bit the same; only the buffer round trips between them are gone.
 *   pre: a gain applied to the input first (the master level; 1 for the tests)
 *   lr:  when given, the limited output goes there as interleaved int16 scaled by ot and l / r
 *        are left as they were before the limiter (the caller does not read them); else l / r
 *        get the limited signal, as fx_process always did */
void fx_process_out(fx_t *f, float *l, float *r, float pre, int16_t *lr, float ot, int n)
{
    if (n > BLOCK) n = BLOCK;
    /* wash amount: per block */
    if (f->on[PT_FX_REVERB_WASH]) { f->wash += (float)n / (0.4f * SR_F); if (f->wash > 1.f) f->wash = 1.f; }
    else if (f->wash > 0.f) { f->wash -= (float)n / (1.5f * SR_F); if (f->wash < 0.f) f->wash = 0.f; }
    /* the throws, only when one is held or still fading (one test, the same ones each block
     * function makes for itself); idle, the level folds into the drive pass */
    int busy = f->on[PT_FX_STUTTER] || f->stut_mix > 0.f
            || f->on[PT_FX_FILTER_SWEEP] || f->filt_pos > 0.f
            || f->on[PT_FX_LOW_CUT] || f->lc_pos > 0.f
            || f->on[PT_FX_HIGH_CUT] || f->hc_pos > 0.f
            || f->dly_active || f->tape_state || f->tone_on || f->spread_on;
    if (busy) {
        for (int i = 0; i < n; i++) { l[i] *= pre; r[i] *= pre; }
        pre = 1.f;
        stutter_block(f, l, r, n);
        filter_block(f, l, r, n);
        lowcut_block(f, l, r, n);
        highcut_block(f, l, r, n);
        delay_block(f, l, r, n);     /* before the tape stop, so a stop drags the echoes down with it */
        tape_block(f, l, r, n);
        tone_block(f, l, r, n);
        spread_block(f, l, r, n);
    }
    /* pass 1: DRIVE (the kick's peaks rounded before the glue measures the bus) and the RMS sum */
    float ss = 0.f;
    if (f->drive_on) {
        const float g = f->drive_g, o = f->drive_out;
        for (int i = 0; i < n; i++) {
            float xl = fast_sat((l[i] * pre) * g) * o;
            float xr = fast_sat((r[i] * pre) * g) * o;
            l[i] = xl; r[i] = xr;
            ss += xl * xl + xr * xr;
        }
    } else if (pre != 1.f) {
        for (int i = 0; i < n; i++) {
            float xl = l[i] * pre, xr = r[i] * pre;
            l[i] = xl; r[i] = xr;
            ss += xl * xl + xr * xr;
        }
    } else {
        for (int i = 0; i < n; i++) ss += l[i] * l[i] + r[i] * r[i];
    }
    /* pass 2: the GLUE's gain ramp and the limiter's peak */
    float g, dg, pk = 0.f;
    comp_gain(f, ss, n, &g, &dg);
    for (int i = 0; i < n; i++) {
        float xl = l[i] * g, xr = r[i] * g;
        l[i] = xl; r[i] = xr; g += dg;
        pk = fmaxf(pk, fabsf(xl));
        pk = fmaxf(pk, fabsf(xr));
    }
    /* pass 3: the limiter, to +-1, and the output */
    g = limiter_gain(f, pk, n);
    if (lr) {
        for (int i = 0; i < n; i++) {
            float xl = fminf(1.f, fmaxf(-1.f, l[i] * g));
            float xr = fminf(1.f, fmaxf(-1.f, r[i] * g));
            lr[2 * i]     = (int16_t)(xl * ot);
            lr[2 * i + 1] = (int16_t)(xr * ot);
        }
    } else {
        for (int i = 0; i < n; i++) {
            l[i] = fminf(1.f, fmaxf(-1.f, l[i] * g));
            r[i] = fminf(1.f, fmaxf(-1.f, r[i] * g));
        }
    }
}

void fx_process(fx_t *f, float *l, float *r, int n)
{
    fx_process_out(f, l, r, 1.f, 0, 0.f, n);
}
