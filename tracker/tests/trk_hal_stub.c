/* trk_hal_stub.c: in-memory HAL for the tracker tests. */
#ifdef PT_TRK_TEST
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "trk/pt_hal_compat.h"
#include "trk_test.h"

static uint8_t slots[PT_SAVE_SLOTS][PT_SAVE_BYTES];
static int slot_len[PT_SAVE_SLOTS];
static uint32_t fake_us = 0;

void trk_hal_reset(void) { memset(slot_len, 0, sizeof slot_len); fake_us = 0; }
int trk_hal_slot_len(int slot) { return slot_len[slot]; }

uint32_t pt_hal_us(void) { fake_us += 1000; return fake_us; }
uint32_t pt_hal_audio_queued(void) { return 0; }

int pt_hal_save(int slot, const void *data, int len)
{
    if (slot < 0 || slot >= PT_SAVE_SLOTS || len < 0 || len > PT_SAVE_BYTES) return -1;
    memcpy(slots[slot], data, (size_t)len);
    slot_len[slot] = len;
    return 0;
}

int pt_hal_load(int slot, void *data, int len)
{
    int n;
    if (slot < 0 || slot >= PT_SAVE_SLOTS) return -1;
    n = slot_len[slot] < len ? slot_len[slot] : len;
    memcpy(data, slots[slot], (size_t)n);
    return n;
}

void pt_hal_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
#endif
