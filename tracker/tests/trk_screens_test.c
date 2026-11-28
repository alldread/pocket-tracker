/* trk_screens_test.c: renders every view to build/screens/<view>.png (and
 * .ppm) so a human can look, checks each is non blank and contains the
 * accent colour, and times a full redraw. */
#ifdef PT_TRK_TEST
#include <time.h>
#include "trk/app.h"
#include "ui/screens.h"
#include "ui/draw.h"
#include "trk_test.h"

static uint8_t fb[PT_W * PT_H];
static uint16_t pal[256];
static const char *outdir = "build/screens";

/* ---- minimal PNG writer (stored deflate) ---- */
static uint32_t crc_table[256];
static void crc_init(void)
{
    uint32_t c; int n, k;
    for (n = 0; n < 256; n++) { c = (uint32_t)n; for (k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; crc_table[n] = c; }
}
static uint32_t crc(const uint8_t *p, size_t n, uint32_t c) { size_t i; c ^= 0xFFFFFFFFu; for (i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8); return c ^ 0xFFFFFFFFu; }
static void be32(FILE *f, uint32_t v) { fputc(v >> 24, f); fputc((v >> 16) & 255, f); fputc((v >> 8) & 255, f); fputc(v & 255, f); }
static void chunk(FILE *f, const char *type, const uint8_t *data, size_t n)
{
    uint32_t c;
    be32(f, (uint32_t)n);
    fwrite(type, 1, 4, f);
    if (n) fwrite(data, 1, n, f);
    c = crc((const uint8_t *)type, 4, 0);
    c = crc(data, n, c);
    be32(f, c);
}

static void write_png(const char *path)
{
    FILE *f = fopen(path, "wb");
    static uint8_t raw[PT_H * (1 + PT_W * 3)];
    static uint8_t z[sizeof raw + (sizeof raw / 65535 + 1) * 5 + 6];
    size_t rawn = sizeof raw, zi = 0, pos = 0;
    uint32_t a = 1, b = 0;
    uint8_t hdr[13];
    int x, y;
    size_t i;
    if (!f) return;
    for (y = 0; y < PT_H; y++) {
        raw[y * (1 + PT_W * 3)] = 0;
        for (x = 0; x < PT_W; x++) {
            uint16_t c = pal[fb[y * PT_W + x]];
            uint8_t *p = &raw[y * (1 + PT_W * 3) + 1 + x * 3];
            p[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            p[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            p[2] = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    for (i = 0; i < rawn; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    z[zi++] = 0x78; z[zi++] = 0x01;
    while (pos < rawn) {
        size_t n = rawn - pos > 65535 ? 65535 : rawn - pos;
        z[zi++] = (uint8_t)(pos + n == rawn);
        z[zi++] = (uint8_t)(n & 255); z[zi++] = (uint8_t)(n >> 8);
        z[zi++] = (uint8_t)(~n & 255); z[zi++] = (uint8_t)((~n >> 8) & 255);
        memcpy(z + zi, raw + pos, n); zi += n; pos += n;
    }
    z[zi++] = (uint8_t)((b << 8 >> 24) & 255); z[zi++] = (uint8_t)((b >> 8) & 255);
    z[zi++] = (uint8_t)((a >> 8) & 255); z[zi++] = (uint8_t)(a & 255);
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    hdr[0] = 0; hdr[1] = 0; hdr[2] = PT_W >> 8; hdr[3] = PT_W & 255;
    hdr[4] = 0; hdr[5] = 0; hdr[6] = PT_H >> 8; hdr[7] = PT_H & 255;
    hdr[8] = 8; hdr[9] = 2; hdr[10] = 0; hdr[11] = 0; hdr[12] = 0;
    chunk(f, "IHDR", hdr, 13);
    chunk(f, "IDAT", z, zi);
    chunk(f, "IEND", 0, 0);
    fclose(f);
}

static void write_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    int i;
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", PT_W, PT_H);
    for (i = 0; i < PT_W * PT_H; i++) {
        uint16_t c = pal[fb[i]];
        fputc(((c >> 11) & 31) * 255 / 31, f); fputc(((c >> 5) & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
}

static void shoot(const char *name)
{
    char path[256];
    int i, accent = 0, text = 0;
    pt_ui_t *ui = pt_app_ui();
    ui->dirty = 1;
    pt_screens_draw(fb, pal, ui, pt_app_song(), pt_app_seq());
    for (i = 0; i < PT_W * PT_H; i++) { if (fb[i] == PT_C_ACCENT) accent++; if (fb[i] == PT_C_TEXT) text++; }
    CHECK(accent > 20);
    CHECK(text > 200);
    snprintf(path, sizeof path, "%s/%s.png", outdir, name); write_png(path);
    snprintf(path, sizeof path, "%s/%s.ppm", outdir, name); write_ppm(path);
    fprintf(stderr, "  wrote %s (%d accent px, %d text px)\n", path, accent, text);
}

/* The SYNTH knob panel is cream and brown, not the tracker's dark palette: check its own colours,
 * the lit page LED and the selected knob's underline instead of accent and text pixels. */
static void shoot_panel(const char *name)
{
    char path[256];
    int i, cream = 0, lcd = 0, white = 0;
    pt_ui_t *ui = pt_app_ui();
    int page = (ui->inst_cursor - PT_IC_PARAM0) / PT_SYN_KNOBS, slot = (ui->inst_cursor - PT_IC_PARAM0) % PT_SYN_KNOBS;
    CHECK(pt_inst_panel(ui, pt_app_song()));
    pt_screens_draw(fb, pal, ui, pt_app_song(), pt_app_seq());
    for (i = 0; i < PT_W * PT_H; i++) { if (fb[i] == PT_C_SN_CREAM) cream++; if (fb[i] == PT_C_SN_LCDT) lcd++; if (fb[i] == PT_C_WHITE) white++; }
    CHECK(cream > PT_W * PT_H / 3);
    CHECK(lcd > 100);                                       /* name, value, bar */
    CHECK(white > 60);                                      /* LED rings and pointers */
    CHECK_EQ(fb[42 * PT_W + 10 + page * 28 + 12], PT_C_WHITE);  /* page LED lit */
    CHECK_EQ(fb[170 * PT_W + 27 + slot * 53], PT_C_SN_BROWN);   /* underline under the knob */
    snprintf(path, sizeof path, "%s/%s.png", outdir, name); write_png(path);
    snprintf(path, sizeof path, "%s/%s.ppm", outdir, name); write_ppm(path);
    fprintf(stderr, "  wrote %s (%d cream px, %d white px)\n", path, cream, white);
}

/* The MIXER page: cream, the selected strip on the darker cream, its fader cap where track_vol
 * puts it, a muted strip's red LED, and the meter lit to the fake level. */
static void shoot_mixer(const char *name)
{
    char path[256];
    int i, cream = 0, sel, x;
    pt_ui_t *ui = pt_app_ui();
    pt_song_t *s = pt_app_song();
    sel = ui->track; x = 10 + sel * 34;
    CHECK_EQ(pt_page(ui, s), PT_PAGE_MIXER);
    pt_screens_draw(fb, pal, ui, s, pt_app_seq());
    for (i = 0; i < PT_W * PT_H; i++) if (fb[i] == PT_C_SN_CREAM) cream++;
    CHECK(cream > PT_W * PT_H / 3);
    CHECK_EQ(fb[52 * PT_W + x - 1], PT_C_SN_CREAM2);                          /* selected strip */
    CHECK_EQ(fb[52 * PT_W + 10 + ((sel + 1) % 8) * 34 - 1], PT_C_SN_CREAM);    /* the others */
    CHECK_EQ(fb[(170 - s->track_vol[sel] * 104 / 255 + 1) * PT_W + x + 12], PT_C_WHITE);  /* the cap's line */
    CHECK_EQ(fb[200 * PT_W + x + 14], PT_C_SN_BROWN);                         /* name underline */
    snprintf(path, sizeof path, "%s/%s.png", outdir, name); write_png(path);
    snprintf(path, sizeof path, "%s/%s.ppm", outdir, name); write_ppm(path);
    fprintf(stderr, "  wrote %s (%d cream px)\n", path, cream);
}

/* The DRUMS page: cream, the drum's pad lit brown, its hits' LEDs white, the knob underline. */
static void shoot_drums(const char *name)
{
    char path[256];
    int i, cream = 0, pad;
    pt_ui_t *ui = pt_app_ui();
    pt_song_t *s = pt_app_song();
    uint8_t st[PT_STEPS];
    CHECK_EQ(pt_page(ui, s), PT_PAGE_DRUMS);
    pad = pt_drum_shown_pad(ui, s);
    pt_screens_draw(fb, pal, ui, s, pt_app_seq());
    for (i = 0; i < PT_W * PT_H; i++) if (fb[i] == PT_C_SN_CREAM) cream++;
    CHECK(cream > PT_W * PT_H / 4);
    CHECK_EQ(fb[52 * PT_W + 10 + pad * 34 + 1], PT_C_SN_BROWN);              /* the lit pad */
    CHECK_EQ(fb[52 * PT_W + 10 + ((pad + 1) % 9) * 34 + 1], PT_C_SN_BTN);    /* the others */
    pt_drum_kit_steps(s, ui, pad, st);
    for (i = 0; i < PT_STEPS; i++)
        CHECK_EQ(fb[83 * PT_W + 10 + i * 19 + i / 4 + 7], st[i] == 1 ? PT_C_WHITE : st[i] == 2 ? PT_C_SN_LEDOFF : PT_C_SN_LEDDK);
    snprintf(path, sizeof path, "%s/%s.png", outdir, name); write_png(path);
    snprintf(path, sizeof path, "%s/%s.ppm", outdir, name); write_ppm(path);
    fprintf(stderr, "  wrote %s (%d cream px)\n", path, cream);
}

/* The BASS page: silver, the wave switch from the value, the picked item underlined in ink. */
static void shoot_bass(const char *name)
{
    char path[256];
    int i, sil = 0;
    pt_ui_t *ui = pt_app_ui();
    pt_song_t *s = pt_app_song();
    int wave = s->inst[ui->inst_id].param[6];
    CHECK_EQ(pt_page(ui, s), PT_PAGE_BASS);
    pt_screens_draw(fb, pal, ui, s, pt_app_seq());
    for (i = 0; i < PT_W * PT_H; i++) if (fb[i] == PT_C_BS_SIL) sil++;
    CHECK(sil > PT_W * PT_H / 3);
    CHECK_EQ(fb[43 * PT_W + 51], wave < 0x60 ? PT_C_BS_INK : PT_C_BS_SIL2);   /* SAW */
    CHECK_EQ(fb[43 * PT_W + 87], wave < 0x60 ? PT_C_BS_SIL2 : PT_C_BS_INK);   /* SQR */
    snprintf(path, sizeof path, "%s/%s.png", outdir, name); write_png(path);
    snprintf(path, sizeof path, "%s/%s.ppm", outdir, name); write_ppm(path);
    fprintf(stderr, "  wrote %s (%d silver px)\n", path, sil);
}

static void audio(int frames) { int16_t buf[128]; while (frames > 0) { pt_app_render(buf, 64); frames -= 64; } }

int main(int argc, char **argv)
{
    pt_ui_t *ui;
    pt_seq_t *q;
    pt_buttons_t b; pt_keyboard_t k;
    int i, j;
    if (argc > 1) outdir = argv[1];
    crc_init();
    trk_hal_reset();
    pt_app_init();
    /* init pushes every used instrument's bytes to the engines, not only the synths (2026-10-21) */
    CHECK_EQ(trk_ev_last_param(0, 2), 0x73);    /* the demo SUBBASS cutoff */
    CHECK_EQ(trk_ev_last_param(5, 2), 0xCC);    /* its sub */
    CHECK_EQ(trk_ev_last_param(3, 0), 0x99);    /* the KICK's level */
    CHECK_EQ(trk_ev_last_param(3, 11), 0xC0);   /* the CLAP's level */
    CHECK_EQ(trk_ev_last_param(10, 4), 0xFF);   /* the EPIANO (KEYS) is pushed with its stock bytes: ENG 1 = the hardware keys */
    CHECK_EQ(trk_ev_last_param(5, 4), 0xFF);    /* its cutoff, opened for the mix */
    CHECK_EQ(trk_ev_last_param(2, 5), 0xCC);    /* the CHOP (SAMPLE) level */
    ui = pt_app_ui(); q = pt_app_seq();
    memset(&b, 0, sizeof b); memset(&k, 0, sizeof k);

    SECTION("font: every printable glyph has pixels and fits 5 columns");
    for (i = 33; i < 127; i++) {
        int bits = 0;
        for (j = 0; j < 8; j++) { bits |= pt_font6x8[i - 32][j]; CHECK_EQ(pt_font6x8[i - 32][j] & 0x07, 0); }
        CHECK(bits != 0);
    }

    SECTION("render each view with the demo song playing");
    pt_seq_play_song(q, 0);
    audio(48000 * 2);            /* two seconds in: bar 2, voices sounding */
    pt_app_tick(&b, &k, 2000);

    ui->view = PT_V_SONG; ui->song_row = 2; ui->track = 3; shoot("song");
    ui->view = PT_V_CHAIN; ui->chain_id = 4; ui->chain_pos = 2; ui->chain_col = 1; shoot("chain");
    ui->view = PT_V_PHRASE; ui->phrase_id = 3; ui->track = 2; ui->phrase_row = 6; ui->phrase_col = PT_PC_FX1; shoot("phrase");
    ui->view = PT_V_PHRASE; ui->phrase_id = 1; ui->track = 0; ui->phrase_row = 2; ui->phrase_col = PT_PC_NOTE;
    ui->sel_on = 1; ui->sel_r0 = 0; ui->sel_c0 = PT_PC_NOTE; ui->phrase_row = 5; ui->phrase_col = PT_PC_INST; shoot("phrase_selection");
    ui->sel_on = 0;
    ui->view = PT_V_INSTRUMENT; ui->inst_id = 6; ui->inst_cursor = PT_IC_PARAM0 + 1;
    ui->inst_list = 1; shoot("instrument");           /* the LEAD is a SYNTH: its generic list */
    ui->inst_list = 0; ui->inst_cursor = PT_IC_PARAM0 + 9; shoot_panel("instrument_synth");
    ui->inst_cursor = PT_IC_PARAM0 + 15; shoot_panel("instrument_synth_amp");
    ui->view = PT_V_TABLE; ui->table_id = 6; ui->track = 6; ui->table_row = 2; ui->table_col = PT_TC_TSP; shoot("table");
    ui->view = PT_V_GROOVE; ui->groove_id = 1; ui->groove_row = 0; shoot("groove");
    ui->view = PT_V_SCENE; ui->scene_id = 2; ui->scene_col = 3; shoot("scene");
    ui->view = PT_V_PROJECT; ui->project_cursor = PT_PR_QUANT; shoot("project");
    ui->project_cursor = PT_PR_DEMO; ui->demo_pick = 1; shoot("project_demo"); ui->demo_pick = 0;
    /* the MIXER's master page: the cursor row's bar is amber, the others dark amber, the empty
     * part of a bar is the panel colour, a full knob fills its bar */
    ui->view = PT_V_MIXER; ui->mixer_page = 1; ui->master_cursor = PT_MK_DUCK; shoot("master");
    CHECK_EQ(pt_page(ui, pt_app_song()), PT_PAGE_NONE);
    CHECK_EQ(pt_app_song()->master[PT_MK_DUCK], 0x80);
    CHECK_EQ(fb[(16 + PT_MK_DUCK * 8 + 3) * PT_W + 18 * 6 + 2], PT_C_ACCENT);          /* DUCK's bar, the cursor */
    CHECK_EQ(fb[(16 + PT_MK_DUCK * 8 + 3) * PT_W + 18 * 6 + 119], PT_C_PANEL);         /* 80: half a bar */
    CHECK_EQ(fb[(16 + PT_MK_VERB_SIZE * 8 + 3) * PT_W + 18 * 6 + 2], PT_C_ACCENT_DK);  /* another knob's bar */
    CHECK_EQ(fb[(16 + PT_MK_DUCK_SYN * 8 + 3) * PT_W + 18 * 6 + 119], PT_C_ACCENT_DK); /* FF: a full bar */
    ui->mixer_page = 0; ui->master_cursor = 0;
    ui->view = PT_V_PERFORM; ui->live = 1; ui->song_row = 3; ui->track = 2;
    ui->group_mask = (1u << PT_KIND_BASS) | (1u << PT_KIND_MIDI_OUT);
    ui->throws_sent = (1u << PT_FX_FILTER_SWEEP) | (1u << PT_FX_REVERB_WASH);
    pt_seq_cue_row(q, 1); audio(64);
    pt_app_message("ROW CUED");
    shoot("perform");
    ui->live = 0; ui->throws_sent = 0; ui->group_mask = 0;

    SECTION("SYNTH panel keys: d-pad picks, A+dir turns through inst_edit, B flips to the list");
    {
        pt_song_t *song = pt_app_song();
        uint8_t was;
        ui->view = PT_V_INSTRUMENT; ui->inst_id = 6; ui->inst_list = 0; ui->inst_cursor = PT_IC_NAME;
        pt_app_keys(0, 3000);
        CHECK_EQ(ui->inst_cursor, PT_IC_PARAM0);            /* panel cursor never rests on NAME */
        pt_app_keys(PT_K_DOWN, 3010); pt_app_keys(0, 3020);
        CHECK_EQ(ui->inst_cursor, PT_IC_PARAM0 + 6);        /* page 2 */
        pt_app_keys(PT_K_RIGHT, 3030); pt_app_keys(0, 3040);
        pt_app_keys(PT_K_RIGHT, 3050); pt_app_keys(0, 3060);
        pt_app_keys(PT_K_RIGHT, 3070); pt_app_keys(0, 3080);
        CHECK_EQ(ui->inst_cursor, PT_IC_PARAM0 + 9);        /* cutoff */
        was = song->inst[6].param[9];
        pt_app_keys(PT_K_EDIT, 3100); pt_app_keys(PT_K_EDIT | PT_K_RIGHT, 3110); pt_app_keys(PT_K_EDIT, 3120);
        CHECK_EQ(song->inst[6].param[9], was + 1);
        pt_app_keys(PT_K_EDIT | PT_K_DOWN, 3130); pt_app_keys(PT_K_EDIT, 3140); pt_app_keys(0, 3150);
        CHECK_EQ(song->inst[6].param[9], was + 1 - 16);
        pt_app_keys(PT_K_DOWN, 3160); pt_app_keys(0, 3170);
        CHECK_EQ(ui->inst_cursor, PT_IC_PARAM0 + 15);       /* page 3 has 4 knobs: clamps */
        pt_app_keys(PT_K_RIGHT, 3180); pt_app_keys(0, 3190);
        CHECK_EQ(ui->inst_cursor, PT_IC_PARAM0 + 15);
        pt_app_keys(PT_K_OPTION, 3200); pt_app_keys(0, 3210);
        CHECK(!pt_inst_panel(ui, song)); CHECK_EQ(ui->inst_list, 1);
        pt_app_keys(PT_K_OPTION, 3220); pt_app_keys(0, 3230);
        CHECK(pt_inst_panel(ui, song));
        pt_app_keys(PT_K_OPTION, 3240); pt_app_keys(PT_K_OPTION | PT_K_RIGHT, 3250); pt_app_keys(0, 3260);
        CHECK_EQ(ui->inst_id, 7); CHECK(pt_inst_panel(ui, song));    /* B+RIGHT: next instrument (the PAD, also a synth: the panel stays), no flip */
        song->inst[6].param[9] = was;
        ui->inst_id = 6;
        clock_t t0 = clock();
        for (i = 0; i < 200; i++) pt_screens_draw(fb, pal, ui, song, q);
        fprintf(stderr, "  %.1f us per SYNTH panel redraw (host clang -O2)\n", (double)(clock() - t0) * 1e6 / CLOCKS_PER_SEC / 200);
    }

    SECTION("MIXER: map, strips, fader, mute and solo, meters redraw on their own");
    {
        pt_song_t *song = pt_app_song();
        int t;
        pt_seq_play_song(q, 3); audio(48000);
        ui->view = PT_V_CHAIN; ui->track = 0; ui->sel_on = 0;
        pt_app_keys(PT_K_SHIFT, 4000); pt_app_keys(PT_K_SHIFT | PT_K_UP, 4010); pt_app_keys(0, 4020);
        CHECK_EQ(ui->view, PT_V_MIXER);                       /* L1+UP from CHAIN */
        pt_app_keys(PT_K_RIGHT, 4030); pt_app_keys(0, 4040);
        pt_app_keys(PT_K_RIGHT, 4050); pt_app_keys(0, 4060);
        CHECK_EQ(ui->track, 2);
        trk_ev_reset();
        pt_app_keys(PT_K_EDIT, 4070); pt_app_keys(PT_K_EDIT | PT_K_DOWN, 4080); pt_app_keys(PT_K_EDIT, 4090);
        pt_app_keys(PT_K_EDIT | PT_K_RIGHT, 4100); pt_app_keys(0, 4110);
        CHECK_EQ(song->track_vol[2], PT_TRACK_VOL_UNITY - 16 + 1);
        CHECK_EQ(trk_ev_last_param(PT_PARAM_TRACK_VOL, 2), PT_TRACK_VOL_UNITY - 15);
        pt_app_keys(PT_K_EDIT, 4120); pt_app_keys(PT_K_EDIT | PT_K_OPTION, 4130); pt_app_keys(0, 4140); audio(64);
        CHECK(q->t[2].mute); CHECK(!q->t[2].solo);            /* A then B: mute */
        pt_app_keys(PT_K_OPTION, 4150); pt_app_keys(PT_K_OPTION | PT_K_EDIT, 4160); pt_app_keys(0, 4170); audio(64);
        CHECK(q->t[2].solo);                                  /* B then A: solo */
        CHECK_EQ(song->track_vol[2], PT_TRACK_VOL_UNITY - 15); /* neither touched the fader */
        pt_app_keys(PT_K_OPTION, 4180); pt_app_keys(PT_K_OPTION | PT_K_EDIT, 4190); pt_app_keys(0, 4200); audio(64);
        CHECK(!q->t[2].solo);
        pt_app_keys(PT_K_RIGHT, 4210); pt_app_keys(0, 4220);  /* T4: the mute stays on T3 */
        for (t = 0; t < 8; t++) trk_fake_level[t] = 0.f;
        trk_fake_level[0] = 1.f; trk_fake_level[1] = 0.1f;   /* 0 dB: 14 LEDs; -20 dB: 7 */
        shoot_mixer("mixer");
        CHECK_EQ(fb[176 * PT_W + 10 + 2 * 34 + 6], PT_C_SN_REDLED);   /* T3 muted */
        CHECK_EQ(fb[(170 - 13 * 8 + 2) * PT_W + 10 + 4], PT_C_SN_AMBER);      /* T1 top LED */
        CHECK_EQ(fb[(170 - 6 * 8 + 2) * PT_W + 10 + 34 + 4], PT_C_WHITE);     /* T2 LED 7 */
        CHECK_EQ(fb[(170 - 7 * 8 + 2) * PT_W + 10 + 34 + 4], PT_C_SN_LEDOFF); /* T2 LED 8 */
        /* a frame with nothing pressed redraws only what moved (the first app frame on the page
         * is the full one, as on the Pocket) */
        pt_app_draw(fb, pal);
        ui->dirty = 0;
        fb[5 * PT_W + 100] = 0x55;                            /* in the wood: nothing redraws it */
        trk_fake_level[1] = 0.f;
        pt_app_draw(fb, pal);
        CHECK_EQ(fb[5 * PT_W + 100], 0x55);
        CHECK_EQ(fb[(170 - 0 * 8 + 2) * PT_W + 10 + 34 + 4], PT_C_SN_LEDOFF); /* T2 meter fell */
        song->track_vol[0] = 0x40; pt_app_draw(fb, pal);       /* a VT command moved T1's fader */
        CHECK_EQ(fb[(170 - 0x40 * 104 / 255 + 1) * PT_W + 10 + 12], PT_C_WHITE);
        CHECK_EQ(fb[(170 - 0xE0 * 104 / 255 + 1) * PT_W + 10 + 12], PT_C_SN_CREAM);
        {
            clock_t t0 = clock();
            for (i = 0; i < 200; i++) { trk_fake_level[i & 7] = (i & 8) ? 0.5f : 0.05f; pt_app_draw(fb, pal); }
            fprintf(stderr, "  %.2f us per MIXER live frame (host clang -O2)\n", (double)(clock() - t0) * 1e6 / CLOCKS_PER_SEC / 200);
            t0 = clock();
            for (i = 0; i < 200; i++) pt_screens_draw(fb, pal, ui, song, q);
            fprintf(stderr, "  %.1f us per MIXER full redraw (host clang -O2)\n", (double)(clock() - t0) * 1e6 / CLOCKS_PER_SEC / 200);
        }
        song->track_vol[0] = PT_TRACK_VOL_UNITY; song->track_vol[2] = PT_TRACK_VOL_UNITY;
        for (t = 0; t < 8; t++) trk_fake_level[t] = 0.f;
        pt_seq_clear_mutes(q);
        pt_app_keys(PT_K_SHIFT, 4300); pt_app_keys(PT_K_SHIFT | PT_K_DOWN, 4310); pt_app_keys(0, 4320);
        CHECK_EQ(ui->view, PT_V_CHAIN);
        ui->view = PT_V_PROJECT;
        pt_app_keys(PT_K_SELECT, 4330); pt_app_keys(0, 4340);
        CHECK_EQ(ui->view, PT_V_MIXER);                       /* the ring: PROJECT, MIXER, SONG */
        pt_app_keys(PT_K_SELECT, 4350); pt_app_keys(0, 4360);
        CHECK_EQ(ui->view, PT_V_SONG);
        pt_seq_stop(q); audio(64);
    }

    SECTION("DRUMS: pads, steps write real notes, knobs through inst_edit, the play head");
    {
        pt_song_t *song = pt_app_song();
        pt_phrase_t keep = song->phrase[1];
        uint8_t st[PT_STEPS];
        int t0n = trk_ev_n;
        (void)t0n;
        song->phrase[1].step[2].note = PT_NOTE_FROM_MIDI(42);   /* the demo kick bar plus a hat on step 3 */
        song->phrase[1].step[2].vel = 0x60; song->phrase[1].step[2].inst = 3;
        ui->view = PT_V_INSTRUMENT; ui->inst_id = 0; ui->inst_list = 0; ui->phrase_id = 1; ui->track = 0;
        ui->drum_row = PT_DR_PADS; ui->drum_step = 0; ui->drum_knob = 0; ui->drum_pad = -1;
        CHECK_EQ(pt_page(ui, song), PT_PAGE_DRUMS);
        CHECK_EQ(song->inst[0].param[3], 0x99);               /* the demo KICK holds the engine's level (0.6 since 2026-10-21) */
        pt_drum_steps(song, 1, 0, st);
        CHECK_EQ(st[0], 1); CHECK_EQ(st[2], 2); CHECK_EQ(st[1], 0);   /* kick, hat, nothing */
        pt_app_keys(PT_K_DOWN, 5000); pt_app_keys(0, 5010);
        CHECK_EQ(ui->drum_row, PT_DR_STEPS);
        pt_app_keys(PT_K_RIGHT, 5020); pt_app_keys(0, 5030);
        pt_app_keys(PT_K_EDIT, 5040); pt_app_keys(0, 5050);          /* A on step 2: a kick */
        CHECK_EQ(song->phrase[1].step[1].note, PT_NOTE_FROM_MIDI(36));
        CHECK_EQ(song->phrase[1].step[1].inst, 0);
        CHECK(song->phrase[1].step[1].vel != PT_NONE);
        pt_app_keys(PT_K_EDIT, 5440); pt_app_keys(0, 5450);          /* again: gone */
        CHECK_EQ(song->phrase[1].step[1].note, PT_NOTE_NONE);
        CHECK_EQ(song->phrase[1].step[1].inst, PT_NONE);
        /* a step that leaves I empty keeps its drum when a hit lands before it */
        song->phrase[1].step[3].note = PT_NOTE_FROM_MIDI(42); song->phrase[1].step[3].inst = PT_NONE;
        pt_app_keys(PT_K_RIGHT, 5460); pt_app_keys(0, 5470);         /* step 3 is the hat: replace */
        pt_app_keys(PT_K_EDIT, 5880); pt_app_keys(0, 5890);
        CHECK_EQ(song->phrase[1].step[2].inst, 0);
        CHECK_EQ(song->phrase[1].step[3].inst, 3);                   /* written in: still the hat */
        /* R1: next pad, L1 tap: back */
        pt_app_keys(PT_K_GROUP, 5900); pt_app_keys(0, 5910);
        CHECK_EQ(ui->inst_id, 1); CHECK_EQ(pt_drum_shown_pad(ui, song), 1);
        pt_app_keys(PT_K_SHIFT, 5920); pt_app_keys(0, 5930);
        CHECK_EQ(ui->inst_id, 0);
        /* the TOM pad has no instrument (slot 05 is the chop): picked, then made by the first hit */
        CHECK_EQ(pt_drum_inst_for_pad(song, 5), -1);
        pt_app_keys(PT_K_OPTION, 5940);
        for (i = 0; i < 4; i++) { pt_app_keys(PT_K_OPTION | PT_K_RIGHT, 5950 + 20 * i); pt_app_keys(PT_K_OPTION, 5960 + 20 * i); }
        CHECK_EQ(ui->inst_id, 13);                                    /* the open hat, pad 4 */
        pt_app_keys(PT_K_OPTION | PT_K_RIGHT, 6030); pt_app_keys(0, 6040);
        CHECK_EQ(pt_drum_shown_pad(ui, song), 5); CHECK_EQ(ui->inst_id, 13);   /* still the open hat's */
        CHECK(!pt_inst_panel(ui, song)); CHECK_EQ(pt_page(ui, song), PT_PAGE_DRUMS);   /* B+dir: no flip to the list */
        pt_app_keys(PT_K_EDIT, 6400); pt_app_keys(0, 6410);
        CHECK_EQ(ui->inst_id, 14); CHECK_EQ(ui->drum_pad, -1);       /* 14 mod 9 = pad 5 */
        CHECK(song->inst[14].used); CHECK_EQ(song->inst[14].kind, PT_KIND_DRUM);
        CHECK(strcmp(song->inst[14].name, "TOM") == 0);
        CHECK_EQ(song->inst[14].param[3], 0x99);                     /* the tom's stock level */
        {   /* the kit: the tom goes to another drum track with that step free, the kick stays */
            int t, found = -1;
            for (t = 0; t < PT_TRACKS; t++) {
                int p = pt_kit_phrase(song, ui, t);
                if (t != 0 && song->track_kind[t] == PT_KIND_DRUM && p >= 0 && song->phrase[p].step[2].inst == 14) found = t;
            }
            CHECK(found > 0);
            CHECK_EQ(pt_kit_home(song, ui, 5), found);
            CHECK_EQ(song->phrase[1].step[2].inst, 0);                /* step 3 of the kick's phrase: still the kick */
            CHECK_EQ(song->phrase[1].step[2].note, PT_NOTE_FROM_MIDI(36));
            pt_drum_kit_steps(song, ui, 5, st);
            CHECK_EQ(st[2], 1);
            pt_app_keys(PT_K_EDIT, 6412); pt_app_keys(0, 6414);        /* A again: off, from that track */
            CHECK_EQ(pt_kit_home(song, ui, 5), -1);
            pt_drum_kit_steps(song, ui, 5, st);
            CHECK_EQ(st[2], 0);
        }
        song->inst[14] = song->inst[15]; song->inst[14].table = 14;  /* put the slot back */
        /* knobs: DOWN, RIGHT to DECAY, A+RIGHT turns, A+B resets to the stock value */
        pt_app_keys(PT_K_SHIFT, 6420); pt_app_keys(0, 6430);         /* back to the kick (L1 tap) */
        ui->inst_id = 0; ui->drum_pad = -1;
        pt_app_keys(PT_K_DOWN, 6440); pt_app_keys(0, 6450);
        pt_app_keys(PT_K_RIGHT, 6460); pt_app_keys(0, 6470);
        CHECK_EQ(ui->drum_row, PT_DR_KNOBS); CHECK_EQ(ui->drum_knob, 1);
        trk_ev_reset();
        pt_app_keys(PT_K_EDIT, 6480); pt_app_keys(PT_K_EDIT | PT_K_RIGHT, 6490); pt_app_keys(0, 6500);
        CHECK_EQ(song->inst[0].param[1], 0x81);
        CHECK_EQ(trk_ev_last_param(1, 0), 0x81);                     /* reached the engine */
        pt_app_keys(PT_K_EDIT, 6510); pt_app_keys(PT_K_EDIT | PT_K_OPTION, 6520); pt_app_keys(0, 6530);
        CHECK_EQ(song->inst[0].param[1], 0x80);
        ui->drum_knob = 3;
        pt_app_keys(PT_K_EDIT, 6540); pt_app_keys(PT_K_EDIT | PT_K_UP, 6550); pt_app_keys(PT_K_EDIT, 6560);
        pt_app_keys(PT_K_EDIT | PT_K_OPTION, 6570); pt_app_keys(0, 6580);
        CHECK_EQ(song->inst[0].param[3], 0x99);                      /* LEVEL resets to the kick's own (0.6) */
        ui->drum_knob = 1;
        shoot_drums("instrument_drums");
        /* B taps to the list and back */
        pt_app_keys(PT_K_OPTION, 6600); pt_app_keys(0, 6610);
        CHECK_EQ(pt_page(ui, song), PT_PAGE_NONE);
        pt_app_keys(PT_K_OPTION, 6620); pt_app_keys(0, 6630);
        CHECK_EQ(pt_page(ui, song), PT_PAGE_DRUMS);

        /* the kit on an empty song row: each new pad takes its own DRUM track (T1 T2 T5 T6 in the
         * demo), a fifth pad takes a free step on T1, a sixth finds no room and replaces */
        {
            int t, chains = 0, kick_p, snare_p, clap_p, hat_p;
            uint8_t k[PT_STEPS];
            ui->song_row = 20; ui->chain_pos = 0;
            for (t = 0; t < PT_TRACKS; t++) CHECK_EQ(song->song[20][t], PT_NONE);
            ui->inst_id = 0; ui->drum_pad = -1; ui->drum_row = PT_DR_STEPS; ui->drum_step = 0;
            pt_app_keys(PT_K_EDIT, 7000); pt_app_keys(0, 7010);        /* kick on step 1 */
            CHECK(song->song[20][0] != PT_NONE);                        /* T1 got a chain */
            kick_p = pt_kit_phrase(song, ui, 0);
            CHECK(kick_p >= 0);
            CHECK_EQ(song->phrase[kick_p].step[0].inst, 0);
            CHECK_EQ(pt_kit_home(song, ui, 0), 0);
            ui->drum_step = 4;
            pt_app_keys(PT_K_GROUP, 7020); pt_app_keys(0, 7030);        /* R1: the snare */
            CHECK_EQ(pt_drum_shown_pad(ui, song), 1);
            pt_app_keys(PT_K_EDIT, 7040); pt_app_keys(0, 7050);        /* snare on step 5 */
            CHECK_EQ(pt_kit_home(song, ui, 1), 1);                      /* T2, its own track */
            snare_p = pt_kit_phrase(song, ui, 1);
            CHECK(snare_p >= 0 && snare_p != kick_p);
            CHECK_EQ(song->phrase[snare_p].step[4].inst, 1);
            CHECK_EQ(song->phrase[kick_p].step[0].inst, 0);             /* the kick is untouched */
            CHECK(!PT_NOTE_IS_PITCH(song->phrase[kick_p].step[4].note));
            pt_app_keys(PT_K_GROUP, 7060); pt_app_keys(0, 7070);        /* clap */
            pt_app_keys(PT_K_EDIT, 7080); pt_app_keys(0, 7090);
            CHECK_EQ(pt_kit_home(song, ui, 2), 4);                      /* T5 */
            clap_p = pt_kit_phrase(song, ui, 4);
            pt_app_keys(PT_K_GROUP, 7100); pt_app_keys(0, 7110);        /* hat */
            pt_app_keys(PT_K_EDIT, 7120); pt_app_keys(0, 7130);
            CHECK_EQ(pt_kit_home(song, ui, 3), 5);                      /* T6 */
            hat_p = pt_kit_phrase(song, ui, 5);
            pt_app_keys(PT_K_GROUP, 7140); pt_app_keys(0, 7150);        /* open hat: no empty drum track left */
            pt_app_keys(PT_K_EDIT, 7160); pt_app_keys(0, 7170);
            CHECK_EQ(pt_kit_home(song, ui, 4), 0);                      /* T1 had step 5 free */
            CHECK_EQ(song->phrase[kick_p].step[4].inst, 13);
            pt_drum_kit_steps(song, ui, 0, k);
            CHECK_EQ(k[0], 1); CHECK_EQ(k[4], 2);                       /* the kick page: step 5 pale, another drum */
            pt_app_keys(PT_K_GROUP, 7180); pt_app_keys(0, 7190);        /* tom: every drum track taken on step 5 */
            CHECK_EQ(pt_drum_shown_pad(ui, song), 5);
            pt_app_keys(PT_K_EDIT, 7200); pt_app_keys(0, 7210);
            CHECK(strstr(ui->msg, "REPLACES") != 0);
            CHECK_EQ(pt_drum_pad_of(song->phrase[pt_kit_phrase(song, ui, ui->track)].step[4].inst), 5);
            song->inst[14] = song->inst[15]; song->inst[14].table = 14;  /* the tom slot back */
            /* the chain each track got repeats its phrase up to the chain position */
            ui->chain_pos = 2;
            pt_app_keys(PT_K_SHIFT, 7220); pt_app_keys(0, 7230);        /* L1 tap: back to the open hat */
            ui->inst_id = 0; ui->drum_pad = -1; ui->drum_step = 8;
            pt_app_keys(PT_K_EDIT, 7240); pt_app_keys(0, 7250);        /* kick on step 9 at chain position 3 */
            CHECK_EQ(pt_kit_home(song, ui, 0), 0);
            CHECK(song->chain[song->song[20][0]].phrase[2] != PT_NONE);
            CHECK_EQ(song->chain[song->song[20][0]].phrase[1], song->chain[song->song[20][0]].phrase[2]);
            CHECK_EQ(song->phrase[pt_kit_phrase(song, ui, 0)].step[8].inst, 0);
            for (t = 0; t < PT_TRACKS; t++) if (song->song[20][t] != PT_NONE) chains++;
            CHECK_EQ(chains, 4);
            /* clean up: free the row again */
            for (t = 0; t < PT_TRACKS; t++) {
                uint8_t c = song->song[20][t];
                int i;
                if (c == PT_NONE) continue;
                for (i = 0; i < PT_CHAIN_LEN; i++) {
                    uint8_t ph = song->chain[c].phrase[i];
                    if (ph != PT_NONE) memset(&song->phrase[ph], 0, sizeof song->phrase[ph]);
                    song->chain[c].phrase[i] = PT_NONE;
                }
                song->song[20][t] = PT_NONE;
            }
            (void)clap_p; (void)hat_p;
            ui->song_row = 0; ui->chain_pos = 0;
        }
        /* playing: a frame without keys moves the play head and nothing else */
        pt_seq_play_phrase(q, 0, 1); audio(48000 / 4);
        ui->dirty = 1; pt_app_draw(fb, pal);
        fb[5 * PT_W + 100] = 0x55;
        audio(48000 / 8);
        pt_app_draw(fb, pal);
        CHECK_EQ(fb[5 * PT_W + 100], 0x55);
        CHECK_EQ(fb[101 * PT_W + 10 + q->t[0].row * 19 + q->t[0].row / 4 + 3], PT_C_SN_BROWN);
        {
            clock_t c0 = clock();
            for (i = 0; i < 200; i++) { audio(400); pt_app_draw(fb, pal); }
            fprintf(stderr, "  %.2f us per DRUMS live frame incl. 400 frames of sequencer (host clang -O2)\n", (double)(clock() - c0) * 1e6 / CLOCKS_PER_SEC / 200);
            c0 = clock();
            for (i = 0; i < 200; i++) pt_screens_draw(fb, pal, ui, song, q);
            fprintf(stderr, "  %.1f us per DRUMS full redraw (host clang -O2)\n", (double)(clock() - c0) * 1e6 / CLOCKS_PER_SEC / 200);
        }
        pt_seq_stop(q); audio(64);
        song->phrase[1] = keep;
        ui->drum_row = PT_DR_PADS;
    }

    SECTION("BASS: switches and knobs through inst_edit, the keyboard lights what plays");
    {
        pt_song_t *song = pt_app_song();
        pt_instrument_t keep = song->inst[2];
        ui->view = PT_V_INSTRUMENT; ui->inst_id = 2; ui->inst_list = 0; ui->bass_item = PT_BASS_SWITCHES;
        CHECK_EQ(pt_page(ui, song), PT_PAGE_BASS);
        CHECK_EQ(song->inst[2].param[0], 0x73);              /* the demo SUBBASS: a Moog style cutoff since 2026-10-21 */
        trk_ev_reset();
        pt_app_keys(PT_K_EDIT, 7000); pt_app_keys(PT_K_EDIT | PT_K_RIGHT, 7010); pt_app_keys(0, 7020);
        CHECK_EQ(song->inst[2].param[0], 0x74);
        CHECK_EQ(trk_ev_last_param(0, 2), 0x74);             /* reached the engine */
        pt_app_keys(PT_K_EDIT, 7030); pt_app_keys(PT_K_EDIT | PT_K_OPTION, 7040); pt_app_keys(0, 7050);
        CHECK_EQ(song->inst[2].param[0], 0x8C);              /* A+B: stock */
        pt_app_keys(PT_K_UP, 7060); pt_app_keys(0, 7070);
        CHECK_EQ(ui->bass_item, 0);                           /* WAVE */
        pt_app_keys(PT_K_EDIT, 7080); pt_app_keys(0, 7090);
        CHECK_EQ(song->inst[2].param[6], 0x80);              /* SQR */
        CHECK_EQ(trk_ev_last_param(6, 2), 0x80);
        shoot_bass("instrument_bass_sqr");
        pt_app_keys(PT_K_EDIT, 7500); pt_app_keys(0, 7510);
        CHECK_EQ(song->inst[2].param[6], 0x00);              /* SAW */
        pt_app_keys(PT_K_RIGHT, 7520); pt_app_keys(0, 7530);
        pt_app_keys(PT_K_EDIT, 7540); pt_app_keys(0, 7550);
        CHECK_EQ(song->inst[2].param[5], 0x00);              /* SUB off */
        pt_app_keys(PT_K_EDIT, 7960); pt_app_keys(0, 7970);
        CHECK_EQ(song->inst[2].param[5], 0x66);              /* back on at stock */
        pt_app_keys(PT_K_RIGHT, 7980); pt_app_keys(0, 7990);
        pt_app_keys(PT_K_EDIT, 8000); pt_app_keys(0, 8010);
        CHECK_EQ(song->inst[2].param[4], 0x60);              /* GLIDE on */
        pt_app_keys(PT_K_DOWN, 8020); pt_app_keys(0, 8030);
        CHECK_EQ(ui->bass_item, PT_BASS_SWITCHES + 4);        /* DRIVE, under GLIDE */
        pt_app_keys(PT_K_LEFT, 8040); pt_app_keys(0, 8050);
        pt_app_keys(PT_K_LEFT, 8060); pt_app_keys(0, 8070);
        pt_app_keys(PT_K_LEFT, 8080); pt_app_keys(0, 8090);
        pt_app_keys(PT_K_LEFT, 8100); pt_app_keys(0, 8110);
        pt_app_keys(PT_K_LEFT, 8120); pt_app_keys(0, 8130);
        CHECK_EQ(ui->bass_item, PT_BASS_SWITCHES);            /* CUTOFF, clamps */
        /* the keyboard: a held E2 on the bass track lights its white key, live */
        q->t[2].inst = 2; q->t[2].note = 40;
        ui->dirty = 1; pt_app_draw(fb, pal);
        CHECK_EQ(fb[(158 + 25) * PT_W + 10 + 9 * 7 + 2], PT_C_BS_ORANGE);   /* E2 */
        shoot_bass("instrument_bass");
        ui->dirty = 0;
        fb[5 * PT_W + 100] = 0x55;
        q->t[2].note = 42;                                    /* F#2: a black key */
        pt_app_draw(fb, pal);
        CHECK_EQ(fb[5 * PT_W + 100], 0x55);
        CHECK_EQ(fb[(158 + 25) * PT_W + 10 + 9 * 7 + 2], PT_C_BS_KEY);
        CHECK_EQ(fb[(158 + 14) * PT_W + 10 + 10 * 7 + 4 + 2], PT_C_BS_ORANGE);
        {
            clock_t c0 = clock();
            for (i = 0; i < 200; i++) { q->t[2].note = (uint8_t)(36 + (i & 7)); pt_app_draw(fb, pal); }
            fprintf(stderr, "  %.2f us per BASS live frame, a new note every frame (host clang -O2)\n", (double)(clock() - c0) * 1e6 / CLOCKS_PER_SEC / 200);
            c0 = clock();
            for (i = 0; i < 200; i++) pt_screens_draw(fb, pal, ui, song, q);
            fprintf(stderr, "  %.1f us per BASS full redraw (host clang -O2)\n", (double)(clock() - c0) * 1e6 / CLOCKS_PER_SEC / 200);
        }
        q->t[2].note = PT_NONE;
        pt_app_keys(PT_K_OPTION, 8200); pt_app_keys(0, 8210);
        CHECK_EQ(pt_page(ui, song), PT_PAGE_NONE);            /* B: the list */
        pt_app_keys(PT_K_OPTION, 8220); pt_app_keys(0, 8230);
        CHECK_EQ(pt_page(ui, song), PT_PAGE_BASS);
        song->inst[2] = keep;
    }

    SECTION("full redraw cost on this host");
    {
        clock_t t0 = clock();
        int n = 200;
        for (i = 0; i < n; i++) { ui->view = (i & 1) ? PT_V_PHRASE : PT_V_PERFORM; ui->dirty = 1; pt_screens_draw(fb, pal, ui, pt_app_song(), q); }
        fprintf(stderr, "  %.1f us per full redraw (host clang -O2)\n", (double)(clock() - t0) * 1e6 / CLOCKS_PER_SEC / n);
    }

    SECTION("pt_app_draw only redraws when dirty or playing");
    {
        pt_seq_stop(q); audio(64);
        ui->view = PT_V_SONG; ui->dirty = 1;
        pt_app_draw(fb, pal);
        memset(fb, 0x55, sizeof fb);
        pt_app_draw(fb, pal);
        CHECK_EQ(fb[0], 0x55);                 /* untouched: nothing changed */
        ui->dirty = 1;
        pt_app_draw(fb, pal);
        CHECK_EQ(fb[PT_W * 100 + 5], PT_C_BG);
    }

    SECTION("playing: SONG and PROJECT redraw per step, not per tick; TABLE follows its row");
    {
        /* every instrument runs its table at TIC 1, so a table row moves on every tick (6 a step);
         * only the TABLE view shows it. Count full redraws over four 16th steps of the drop (a
         * redraw clears the sentinel pixel), drawing after every 64 frame block like the Pocket. */
        static const int views[3] = { PT_V_SONG, PT_V_PROJECT, PT_V_TABLE };
        int redraws[3], skipped_ok[3], v;
        const int frames = 4 * 5625;             /* 128 BPM: a 16th is 5625 frames, a tick 937.5 */
        for (v = 0; v < 3; v++) {
            int f, all_skips_report = 1;
            pt_seq_play_song(q, 3); audio(48000 / 2);
            ui->view = views[v]; ui->table_id = 3;     /* the HAT's table: T5 plays it in the drop */
            ui->dirty = 1; pt_app_draw(fb, pal);
            redraws[v] = 0;
            for (f = 0; f < frames; f += 64) {
                fb[5 * PT_W + 100] = 0x55;
                audio(64);
                pt_app_draw(fb, pal);
                if (fb[5 * PT_W + 100] != 0x55) redraws[v]++;
                else if (pt_app_drawn()) all_skips_report = 0;   /* nothing drawn must say so */
            }
            skipped_ok[v] = all_skips_report;
            pt_seq_stop(q); audio(64);
        }
        fprintf(stderr, "  full redraws over 4 steps: SONG %d PROJECT %d TABLE %d\n", redraws[0], redraws[1], redraws[2]);
        CHECK(redraws[0] >= 3 && redraws[0] <= 6);    /* once a step (4), plus the odd bar or row change */
        CHECK(redraws[1] >= 3 && redraws[1] <= 6);
        CHECK(redraws[2] >= 20);                      /* about 24: the table's play row moves every tick */
        CHECK(skipped_ok[0] && skipped_ok[1] && skipped_ok[2]);
    }

    TEST_END("trk_screens_test");
}
#else
int main(void) { return 0; }
#endif
