/* src/tracker/hal/pt_hal_common.c: helpers shared by both backends. */
#include "pt_hal_platform.h"

/* Pan law used by BOTH backends so host renders match the Pocket:
 * centre (128) is full volume on both sides, hard left (0) silences the
 * right side, hard right (255) silences the left side, linear in between. */
void pt_hal_pan_to_lr(int vol255, int pan0_255, int *vol_l, int *vol_r)
{
    if (vol255 < 0) vol255 = 0;
    if (vol255 > 255) vol255 = 255;
    if (pan0_255 < 0) pan0_255 = 0;
    if (pan0_255 > 255) pan0_255 = 255;
    int l = (255 - pan0_255) * 2; if (l > 255) l = 255;
    int r = pan0_255 * 2;         if (r > 255) r = 255;
    *vol_l = (vol255 * l + 127) / 255;
    *vol_r = (vol255 * r + 127) / 255;
}
