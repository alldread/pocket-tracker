/* draw.h: tiny drawing library for the 320x240 8 bit indexed framebuffer.
 * Everything clips to the screen. Text is the 6x8 font (pt_font6x8) and a
 * 2x version (12x16) for the performance screen. No allocation. */
#ifndef PT_DRAW_H
#define PT_DRAW_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PT_FONT_W 6
#define PT_FONT_H 8

/* Palette indices. Dark background, high contrast, one amber accent. */
enum {
    PT_C_BG = 0,      /* near black */
    PT_C_TEXT,        /* light grey */
    PT_C_DIM,         /* dim grey for empty cells and labels */
    PT_C_ACCENT,      /* amber: cursor, titles */
    PT_C_ACCENT_DK,   /* dark amber */
    PT_C_CURSOR_TXT,  /* black text on the cursor */
    PT_C_PLAY,        /* playhead row background (teal) */
    PT_C_WHITE,
    PT_C_RED,         /* mute / stop */
    PT_C_GREEN,       /* play / on */
    PT_C_PANEL,       /* slightly lighter background */
    PT_C_SEL,         /* selection background (blue grey) */
    PT_C_CUE,         /* cue / queued (cyan) */
    PT_C_COUNT
};
/* The SYNTH knob panel (a hardware synth front panel look), in free entries from 16 up. */
enum {
    PT_C_SN_CREAM = 16, /* panel */
    PT_C_SN_CREAM2,     /* section bar */
    PT_C_SN_CREAM3,     /* rules */
    PT_C_SN_BROWN,      /* labels */
    PT_C_SN_BROWNL,     /* light labels */
    PT_C_SN_WOOD,       /* side cheeks */
    PT_C_SN_WOODD,
    PT_C_SN_WOODL,
    PT_C_SN_LCD,        /* display glass */
    PT_C_SN_LCDT,       /* display text */
    PT_C_SN_LCDD,       /* display dim text */
    PT_C_SN_KNOB,       /* knob cap */
    PT_C_SN_KNOBL,      /* knob rim and highlight */
    PT_C_SN_LEDOFF,     /* unlit LED */
    PT_C_SN_BTN,        /* button face */
    PT_C_SN_SHADOW,     /* drop shadows */
    PT_C_SN_BEZEL,      /* display bezel */
    PT_C_SN_BTNHI,      /* button top edge */
    PT_C_SN_SCREW,
    PT_C_SN_SCREWD,
    PT_C_SN_AMBER,      /* MIXER: the top meter LEDs */
    PT_C_SN_REDLED,     /* MIXER: a lit mute LED */
    PT_C_SN_G1,         /* DRUMS: the step buttons' four 808 colour groups */
    PT_C_SN_G2,
    PT_C_SN_G3,
    PT_C_SN_G4,
    PT_C_SN_LEDDK,      /* DRUMS: an unlit step LED */
    PT_C_BS_SIL,        /* BASS: the silver acid box */
    PT_C_BS_SIL2,       /* unlit switch */
    PT_C_BS_SIL3,       /* rules, switch shadows, unlit ring dots */
    PT_C_BS_INK,        /* bars, labels, knob caps, black keys */
    PT_C_BS_INKL,       /* knob rim */
    PT_C_BS_ORANGE,     /* lit ring dots, glide, the keys that play */
    PT_C_BS_GREY,       /* POCKET TRACKER */
    PT_C_BS_HINT,       /* the hints */
    PT_C_BS_KEY,        /* white keys */
    PT_C_SN_END
};
#define PT_C_NONE 0xFF  /* transparent background */

extern const uint8_t pt_font6x8[96][8];

void pt_draw_begin(uint8_t *fb);              /* target for all calls below */
void pt_draw_palette(uint16_t *pal565);       /* fills the 256 entry palette */
void pt_clear(uint8_t c);
void pt_fill(int x, int y, int w, int h, uint8_t c);
void pt_rect(int x, int y, int w, int h, uint8_t c);   /* 1 px outline */
void pt_hline(int x, int y, int w, uint8_t c);
void pt_vline(int x, int y, int h, uint8_t c);
void pt_char(int x, int y, char ch, uint8_t fg, uint8_t bg);
void pt_text(int x, int y, const char *s, uint8_t fg, uint8_t bg);
void pt_char_big(int x, int y, char ch, uint8_t fg, uint8_t bg);   /* 12x16 */
void pt_text_big(int x, int y, const char *s, uint8_t fg, uint8_t bg);
/* Column/row helpers: cell (cx, cy) in 6x8 units. */
#define PT_CX(cx) ((cx) * PT_FONT_W)
#define PT_CY(cy) ((cy) * PT_FONT_H)

#ifdef __cplusplus
}
#endif
#endif /* PT_DRAW_H */
