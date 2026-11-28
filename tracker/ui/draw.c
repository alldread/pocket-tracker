/* draw.c: framebuffer primitives. */
#include "draw.h"
#include "trk/pt_hal_compat.h"

static uint8_t *g_fb = 0;

void pt_draw_begin(uint8_t *fb) { g_fb = fb; }

static uint16_t rgb565(int r, int g, int b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void pt_draw_palette(uint16_t *pal)
{
    int i;
    for (i = 0; i < 256; i++) pal[i] = 0;
    pal[PT_C_BG]         = rgb565(0x0C, 0x0C, 0x10);
    pal[PT_C_TEXT]       = rgb565(0xE4, 0xE4, 0xE8);
    pal[PT_C_DIM]        = rgb565(0x62, 0x62, 0x70);
    pal[PT_C_ACCENT]     = rgb565(0xFF, 0xB0, 0x20);
    pal[PT_C_ACCENT_DK]  = rgb565(0x7A, 0x54, 0x10);
    pal[PT_C_CURSOR_TXT] = rgb565(0x10, 0x0C, 0x00);
    pal[PT_C_PLAY]       = rgb565(0x12, 0x46, 0x46);
    pal[PT_C_WHITE]      = rgb565(0xFF, 0xFF, 0xFF);
    pal[PT_C_RED]        = rgb565(0xE8, 0x30, 0x30);
    pal[PT_C_GREEN]      = rgb565(0x30, 0xC8, 0x60);
    pal[PT_C_PANEL]      = rgb565(0x18, 0x18, 0x22);
    pal[PT_C_SEL]        = rgb565(0x2E, 0x40, 0x5C);
    pal[PT_C_CUE]        = rgb565(0x40, 0xC8, 0xFF);
    pal[PT_C_SN_CREAM]   = rgb565(233, 226, 206);
    pal[PT_C_SN_CREAM2]  = rgb565(222, 213, 190);
    pal[PT_C_SN_CREAM3]  = rgb565(205, 194, 168);
    pal[PT_C_SN_BROWN]   = rgb565(92, 58, 34);
    pal[PT_C_SN_BROWNL]  = rgb565(140, 98, 64);
    pal[PT_C_SN_WOOD]    = rgb565(120, 74, 42);
    pal[PT_C_SN_WOODD]   = rgb565(88, 52, 28);
    pal[PT_C_SN_WOODL]   = rgb565(150, 100, 60);
    pal[PT_C_SN_LCD]     = rgb565(28, 30, 34);
    pal[PT_C_SN_LCDT]    = rgb565(236, 238, 240);
    pal[PT_C_SN_LCDD]    = rgb565(80, 84, 92);
    pal[PT_C_SN_KNOB]    = rgb565(58, 38, 24);
    pal[PT_C_SN_KNOBL]   = rgb565(96, 66, 44);
    pal[PT_C_SN_LEDOFF]  = rgb565(190, 182, 160);
    pal[PT_C_SN_BTN]     = rgb565(214, 206, 184);
    pal[PT_C_SN_SHADOW]  = rgb565(176, 166, 140);
    pal[PT_C_SN_BEZEL]   = rgb565(60, 58, 52);
    pal[PT_C_SN_BTNHI]   = rgb565(240, 234, 218);
    pal[PT_C_SN_SCREW]   = rgb565(180, 170, 150);
    pal[PT_C_SN_SCREWD]  = rgb565(110, 100, 90);
    pal[PT_C_SN_AMBER]   = rgb565(245, 214, 150);
    pal[PT_C_SN_REDLED]  = rgb565(255, 90, 60);
    pal[PT_C_SN_G1]      = rgb565(214, 96, 64);
    pal[PT_C_SN_G2]      = rgb565(232, 160, 72);
    pal[PT_C_SN_G3]      = rgb565(236, 214, 110);
    pal[PT_C_SN_G4]      = rgb565(240, 236, 220);
    pal[PT_C_SN_LEDDK]   = rgb565(150, 140, 120);
    pal[PT_C_BS_SIL]     = rgb565(196, 200, 204);
    pal[PT_C_BS_SIL2]    = rgb565(178, 182, 188);
    pal[PT_C_BS_SIL3]    = rgb565(150, 154, 160);
    pal[PT_C_BS_INK]     = rgb565(36, 38, 42);
    pal[PT_C_BS_INKL]    = rgb565(70, 74, 80);
    pal[PT_C_BS_ORANGE]  = rgb565(232, 120, 40);
    pal[PT_C_BS_GREY]    = rgb565(90, 94, 100);
    pal[PT_C_BS_HINT]    = rgb565(80, 84, 90);
    pal[PT_C_BS_KEY]     = rgb565(250, 250, 250);
}

void pt_clear(uint8_t c)
{
    int i;
    uint32_t v = (uint32_t)c * 0x01010101u;
    uint32_t *p = (uint32_t *)g_fb;
    if (!g_fb) return;
    for (i = 0; i < PT_W * PT_H / 4; i++) p[i] = v;
}

void pt_fill(int x, int y, int w, int h, uint8_t c)
{
    int yy, xx, x1 = x + w, y1 = y + h;
    if (!g_fb) return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > PT_W) x1 = PT_W;
    if (y1 > PT_H) y1 = PT_H;
    for (yy = y; yy < y1; yy++) {
        uint8_t *row = g_fb + yy * PT_W;
        for (xx = x; xx < x1; xx++) row[xx] = c;
    }
}

void pt_hline(int x, int y, int w, uint8_t c) { pt_fill(x, y, w, 1, c); }
void pt_vline(int x, int y, int h, uint8_t c) { pt_fill(x, y, 1, h, c); }

void pt_rect(int x, int y, int w, int h, uint8_t c)
{
    pt_hline(x, y, w, c);
    pt_hline(x, y + h - 1, w, c);
    pt_vline(x, y, h, c);
    pt_vline(x + w - 1, y, h, c);
}

void pt_char(int x, int y, char ch, uint8_t fg, uint8_t bg)
{
    const uint8_t *g;
    int r, cbits;
    unsigned uc = (unsigned char)ch;
    if (!g_fb) return;
    if (uc < 32 || uc > 127) uc = 127;
    g = pt_font6x8[uc - 32];
    if (x <= -PT_FONT_W || x >= PT_W || y <= -PT_FONT_H || y >= PT_H) return;
    for (r = 0; r < PT_FONT_H; r++) {
        int yy = y + r;
        uint8_t bits = g[r];
        uint8_t *row;
        if (yy < 0 || yy >= PT_H) continue;
        row = g_fb + yy * PT_W;
        for (cbits = 0; cbits < PT_FONT_W; cbits++) {
            int xx = x + cbits;
            if (xx < 0 || xx >= PT_W) continue;
            if (bits & (0x80 >> cbits)) row[xx] = fg;
            else if (bg != PT_C_NONE) row[xx] = bg;
        }
    }
}

void pt_text(int x, int y, const char *s, uint8_t fg, uint8_t bg)
{
    while (*s) { pt_char(x, y, *s++, fg, bg); x += PT_FONT_W; }
}

void pt_char_big(int x, int y, char ch, uint8_t fg, uint8_t bg)
{
    const uint8_t *g;
    int r, c;
    unsigned uc = (unsigned char)ch;
    if (!g_fb) return;
    if (uc < 32 || uc > 127) uc = 127;
    g = pt_font6x8[uc - 32];
    for (r = 0; r < PT_FONT_H * 2; r++) {
        int yy = y + r;
        uint8_t bits = g[r >> 1];
        uint8_t *row;
        if (yy < 0 || yy >= PT_H) continue;
        row = g_fb + yy * PT_W;
        for (c = 0; c < PT_FONT_W * 2; c++) {
            int xx = x + c;
            if (xx < 0 || xx >= PT_W) continue;
            if (bits & (0x80 >> (c >> 1))) row[xx] = fg;
            else if (bg != PT_C_NONE) row[xx] = bg;
        }
    }
}

void pt_text_big(int x, int y, const char *s, uint8_t fg, uint8_t bg)
{
    while (*s) { pt_char_big(x, y, *s++, fg, bg); x += PT_FONT_W * 2; }
}
