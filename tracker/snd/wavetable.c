/* wavetable: the synth voice, fixed point. The design is described in wavetable.h. */
#include "wavetable.h"

#include <string.h>

#include "fix.h"

/* Every stage is its own small function with a hardware loop (bfin-elf-gcc 4.3.5 inlines them
 * otherwise and runs out of registers inside the loops: docs/cpu-budget.md). */
#if defined(__GNUC__)
#define WT_KERNEL static __attribute__((noinline))
#else
#define WT_KERNEL static
#endif

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void wt_init(wt_engine_t *e, const void *block)
{
    memset(e, 0, sizeof *e); /* zeroed voices; zero morph keys = empty cache (WT_KEY_NONE) */
    wt_attach(e, block);
}

void wt_attach(wt_engine_t *e, const void *block)
{
    const uint8_t *b = (const uint8_t *)block;
    uint32_t t, n_tables, frames, levels;
    e->valid = 0;
    e->blk = b;
    if (!b)
        return;
    if (rd32(b) != WT_MAGIC0 || rd32(b + 4) != WT_MAGIC1)
        return;
    n_tables = rd32(b + 8);
    frames = rd32(b + 12);
    levels = rd32(b + 16);
    if (n_tables < 1 || n_tables > WT_MAX_TABLES || frames < 1 || frames > 256 ||
        levels < 1 || levels > WT_LEVELS || rd32(b + 20) != WT_FRAME_LEN)
        return;
    /* every table's frames must sit inside the block */
    for (t = 0; t < n_tables; t++) {
        uint32_t off = rd32(b + 32 + t * 32 + 16);
        uint32_t need = levels * frames * WT_FRAME_LEN * 2;
        if (off < 32 + WT_MAX_TABLES * 32 || off + need > rd32(b + 24) || (off & 1))
            return;
    }
    e->n_tables = n_tables;
    e->frames = frames;
    e->levels = levels;
    e->valid = 1; /* last: a reader that sees it set sees the sizes too */
}

void wt_note_on_voice(wt_engine_t *e, int v)
{
    wt_voice_t *vc;
    if (v < 0 || v >= WT_VOICES)
        return;
    vc = &e->voice[v];
    vc->phase[0] = 0;
    vc->phase[1] = 0x40000000u; /* the second oscillator starts a quarter cycle on, so unison never doubles exactly */
    vc->tone.s = 0;
    vc->tone.e = 0;
}

int wt_level_for_inc(const wt_engine_t *e, uint32_t inc)
{
    int L = (int)e->levels - 1;
    while (L > 0 && inc < wt_level_inc[L])
        L--;
    return L;
}

/* dst = a wa + b wb over a whole stored frame (mirror sample included, so dst's mirror is right too). */
WT_KERNEL void morph_block(int16_t *dst, const int16_t *a, const int16_t *b, int16_t wa, int16_t wb, int n)
{
    int i;
    for (i = 0; i < n; i++)
        dst[i] = (int16_t)(mulq15(a[i], wa) + mulq15(b[i], wb));
}

/* out[i] = the frame read at the phase, linearly interpolated between the two nearest samples
 * (p[0] (1 - g) + p[1] g with g the 15 fraction bits below the 8-bit index; the mirror sample keeps
 * p[1] in bounds at index 255). The phase advances by inc[i] + delta per sample. */
WT_KERNEL uint32_t osc_block(const int16_t *m, const int32_t *inc, uint32_t ph, int32_t delta, int16_t *out, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        const int16_t *p = m + (ph >> 24);
        int16_t g = (int16_t)((ph >> 9) & 0x7FFF);
        out[i] = (int16_t)(mulq15(p[0], (int16_t)(32767 - g)) + mulq15(p[1], g));
        ph += (uint32_t)inc[i] + (uint32_t)delta;
    }
    return ph;
}

/* The second (detuned) oscillator, mixed straight into out: out[i] = out[i] ga + osc gb
 * (ga + gb <= 32767, so the sum stays within the oscillators' range). Same read as osc_block. */
WT_KERNEL uint32_t osc_mix_block(const int16_t *m, const int32_t *inc, uint32_t ph, int32_t delta, int16_t *out,
                                 int16_t ga, int16_t gb, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        const int16_t *p = m + (ph >> 24);
        int16_t g = (int16_t)((ph >> 9) & 0x7FFF);
        int16_t y = (int16_t)(mulq15(p[0], (int16_t)(32767 - g)) + mulq15(p[1], g));
        out[i] = (int16_t)(mulq15(out[i], ga) + mulq15(y, gb));
        ph += (uint32_t)inc[i] + (uint32_t)delta;
    }
    return ph;
}

/* In-place one-pole lowpass with error feedback (dsp/common/fix.h lp1), so the lowest cutoffs
 * have no dead zone. */
WT_KERNEL void tone_block(int16_t *x, lp_t *f, int32_t c, int n)
{
    int i;
    for (i = 0; i < n; i++)
        x[i] = (int16_t)lp1(f, x[i], c);
}

WT_KERNEL void zero_block(int16_t *x, int n)
{
    int i;
    for (i = 0; i < n; i++)
        x[i] = 0;
}

/* The morphed frame for (table, level, green): from the cache, or built into the next slot. */
static const int16_t *morph_frame(wt_engine_t *e, uint32_t table, uint32_t level, int32_t green)
{
    uint32_t key = 0x80000000u | (table << 24) | (level << 16) | (uint32_t)green; /* never 0 = WT_KEY_NONE */
    uint32_t i;
    wt_morph_t *m;
    for (i = 0; i < WT_VOICES; i++)
        if (e->morph[i].key == key) {
            e->morph_hits++;
            return e->morph[i].buf;
        }
    e->morph_misses++;
    m = &e->morph[e->morph_next];
    /* round robin without a modulo (a software division on this compiler) */
    e->morph_next = (uint8_t)(e->morph_next + 1u >= WT_VOICES ? 0u : e->morph_next + 1u);
    {
        /* frame position: green spread over frames 0 .. frames - 1, Q15 fraction between two frames */
        uint32_t pos = (uint32_t)green * (e->frames - 1);
        uint32_t fa = pos >> 15, fb = fa + 1;
        int32_t wb = (int32_t)(pos & 0x7FFF), wa = 32767 - wb;
        const uint8_t *base = e->blk + rd32(e->blk + 32 + table * 32 + 16) + level * e->frames * WT_FRAME_LEN * 2;
        const int16_t *a, *b;
        if (fb >= e->frames)
            fb = fa;
        a = (const int16_t *)(base + fa * WT_FRAME_LEN * 2);
        b = (const int16_t *)(base + fb * WT_FRAME_LEN * 2);
        /* the output level rides on the weights: no multiply per sample later */
        morph_block(m->buf, a, b, mulq15((int16_t)wa, WT_LEVEL_Q15), mulq15((int16_t)wb, WT_LEVEL_Q15), WT_FRAME_LEN);
    }
    m->key = key;
    return m->buf;
}

void wt_render_voice(wt_engine_t *e, int v, const int32_t *inc, const int16_t *params, int16_t *out, int n)
{
    wt_voice_t *vc;
    int32_t blue, green, white, orange, c;
    uint32_t table, level;
    const int16_t *m;

    if (n > WT_BLOCK)
        n = WT_BLOCK;
    if (!e->valid || v < 0 || v >= WT_VOICES) {
        zero_block(out, n);
        return;
    }
    vc = &e->voice[v];
    blue = clampi(params[0], 0, 32767);
    green = clampi(params[1], 0, 32767);
    white = clampi(params[2], 0, 32767);
    orange = clampi(params[3], 0, 32767);

    table = ((uint32_t)blue * e->n_tables) >> 15;
    level = (uint32_t)wt_level_for_inc(e, (uint32_t)inc[0]);
    vc->table = (int32_t)table;
    vc->level = (int32_t)level;
    m = morph_frame(e, table, level, green);
    vc->frame = m;
    vc->shape_key = (table << 15) | (uint32_t)green;

    if (white == 0) {
        vc->gain_a = 32767;
        vc->gain_b = 0;
        vc->phase[0] = osc_block(m, inc, vc->phase[0], 0, out, n);
    } else {
        /* (ratio - 1) in Q20 for this knob, then the increment's share of it: inc >> 15 keeps the
         * product inside 32 bits for any pitch below 22 kHz; the two oscillators split it. */
        int32_t e20 = (white * WT_DETUNE_Q20) >> 15;
        int32_t delta = ((inc[0] >> 15) * e20) >> 5;
        int32_t half = delta >> 1;
        int16_t gb, ga;
        wt_unison_gains(white, &ga, &gb);
        vc->gain_a = ga;
        vc->gain_b = gb;
        vc->phase[0] = osc_block(m, inc, vc->phase[0], -half, out, n);
        vc->phase[1] = osc_mix_block(m, inc, vc->phase[1], delta - half, out, ga, gb, n);
    }

    c = wt_tone_table[orange >> 10];
    vc->tone_c = (int16_t)c;
    if (c < 32767)
        tone_block(out, &vc->tone, c, n);
    else {
        vc->tone.s = out[n - 1]; /* keep the state following the signal so turning the knob down later does not thump */
        vc->tone.e = 0;
    }
}

void wt_shape(const wt_engine_t *e, uint32_t table, int32_t green, int16_t *dst)
{
    uint32_t pos, fa, fb;
    int32_t wa, wb;
    const uint8_t *base;
    const int16_t *a, *b;
    if (!e->valid || table >= e->n_tables) {
        zero_block(dst, WT_FRAME_LEN);
        return;
    }
    green = clampi(green, 0, 32767);
    pos = (uint32_t)green * (e->frames - 1);
    fa = pos >> 15;
    fb = fa + 1;
    wb = (int32_t)(pos & 0x7FFF);
    wa = 32767 - wb;
    base = e->blk + rd32(e->blk + 32 + table * 32 + 16); /* level 0 */
    if (fb >= e->frames)
        fb = fa;
    a = (const int16_t *)(base + fa * WT_FRAME_LEN * 2);
    b = (const int16_t *)(base + fb * WT_FRAME_LEN * 2);
    morph_block(dst, a, b, mulq15((int16_t)wa, WT_LEVEL_Q15), mulq15((int16_t)wb, WT_LEVEL_Q15), WT_FRAME_LEN);
}
