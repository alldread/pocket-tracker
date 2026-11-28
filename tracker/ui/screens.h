/* screens.h: draws every view into the framebuffer from the UI state. */
#ifndef PT_SCREENS_H
#define PT_SCREENS_H

#include <stdint.h>
#include "trk/app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Full redraw of the current view (ui->view) plus the palette. */
void pt_screens_draw(uint8_t *fb, uint16_t *pal565, const pt_ui_t *ui,
                     const pt_song_t *song, const pt_seq_t *seq);
/* The pixel art pages that move while playing (MIXER meters, ...): redraw only what changed since
 * the last pt_screens_draw / pt_screens_live of the same page. */
void pt_screens_live(uint8_t *fb, const pt_ui_t *ui, const pt_song_t *song, const pt_seq_t *seq);

#ifdef __cplusplus
}
#endif
#endif /* PT_SCREENS_H */
