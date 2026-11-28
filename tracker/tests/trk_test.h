/* trk_test.h: tiny test harness for the tracker tests (host only).
 * Every tests/trk_*.c is wrapped in #ifdef PT_TRK_TEST so the app Makefile,
 * which compiles every .c under src/tracker, sees an empty file. */
#ifndef PT_TRK_TEST_H
#define PT_TRK_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "trk/track_kinds.h"

static int trk_fails = 0, trk_checks = 0;

#define CHECK(cond) do { trk_checks++; if (!(cond)) { trk_fails++; \
    fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { long _a = (long)(a), _b = (long)(b); trk_checks++; if (_a != _b) { trk_fails++; \
    fprintf(stderr, "  FAIL %s:%d: %s == %s  (%ld vs %ld)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define SECTION(name) fprintf(stderr, "- %s\n", name)
#define TEST_END(name) do { fprintf(stderr, "%s: %d checks, %d failed\n", name, trk_checks, trk_fails); \
    return trk_fails ? 1 : 0; } while (0)

/* Sound event recorder (tests/trk_rec.c): strong pt_snd_* that log calls. */
enum { EV_ON = 1, EV_OFF, EV_PARAM, EV_THROW };
typedef struct { int type, kind, inst, note, vel, track, param, value; uint32_t sample; } trk_ev_t;
#define TRK_EV_MAX 4096
extern trk_ev_t trk_ev[TRK_EV_MAX];
extern int trk_ev_n;
extern uint32_t trk_ev_clock;          /* the recorder stamps events with this */
extern const volatile uint32_t *trk_ev_clock_src; /* or reads it from here when set */
void trk_ev_reset(void);
int  trk_ev_count(int type);
const trk_ev_t *trk_ev_find(int type, int from);   /* index >= from, or 0 */
int  trk_ev_last_param(int param, int track);      /* last value sent, or -99999 */
extern float trk_fake_level[8];                     /* what pt_snd_track_level reports (the MIXER meters) */
extern float trk_master_last[PT_MK_COUNT];          /* the last value pt_snd_master_set got per knob */
extern int trk_master_n;                            /* how many master sets in all */

/* HAL stub (tests/trk_hal_stub.c). */
int trk_hal_slot_len(int slot);
void trk_hal_reset(void);

#endif
