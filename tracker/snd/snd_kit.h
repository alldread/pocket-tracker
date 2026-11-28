/*
 * snd_kit.h: the kit.bin format, shared with tools/pack_kit.py (which writes it).
 *
 * One data file holds a whole kit: a header, a directory and the 16-bit mono PCM of every sample.
 * All little-endian; the directory is read byte by byte so alignment never matters.
 *
 *   header, 32 bytes:   char magic[8] = "PTKIT1\0\0", u32 count, char name[20]
 *   directory:          count x 48 bytes, see pt_kit_entry_t
 *   data:               int16 mono PCM at each entry's offset (bytes from the file start, 4-aligned)
 */
#ifndef PT_SND_KIT_H
#define PT_SND_KIT_H

#include <stdint.h>

#define PT_KIT_MAGIC "PTKIT1\0\0"
#define PT_KIT_HEADER_BYTES 32
#define PT_KIT_ENTRY_BYTES 48
#define PT_KIT_MAX 64
#define PT_KIT_FLAG_LOOP 1      /* play loop_start..loop_end until note off */
#define PT_KIT_FLAG_GATE 2      /* a one shot that stops at note off */

typedef struct {
    char name[16];
    uint32_t offset;            /* bytes from the file start to the first sample */
    uint32_t samples;           /* sample count */
    uint32_t rate;              /* Hz the file was recorded at */
    int32_t root;               /* MIDI note that plays it at `rate` */
    int32_t loop_start, loop_end; /* samples; loop_end <= loop_start = no loop */
    uint8_t choke;              /* choke group 0 = none, 1..8 */
    uint8_t flags;              /* PT_KIT_FLAG_* */
    uint8_t pad[2];
    uint32_t reserved;
} pt_kit_entry_t;

static inline uint32_t pt_kit_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Parse the header; returns the sample count or -1. name may be 0. */
static inline int pt_kit_parse_header(const uint8_t *data, int len, char *name21)
{
    if (!data || len < PT_KIT_HEADER_BYTES) return -1;
    for (int i = 0; i < 8; i++) if (data[i] != (uint8_t)PT_KIT_MAGIC[i]) return -1;
    uint32_t count = pt_kit_rd32(data + 8);
    if (count > PT_KIT_MAX) return -1;
    if ((int)(PT_KIT_HEADER_BYTES + count * PT_KIT_ENTRY_BYTES) > len) return -1;
    if (name21) { for (int i = 0; i < 20; i++) name21[i] = (char)data[12 + i]; name21[20] = 0; }
    return (int)count;
}

/* Read entry i; returns 0 when its PCM lies inside the file, -1 otherwise. */
static inline int pt_kit_entry(const uint8_t *data, int len, int i, pt_kit_entry_t *e)
{
    const uint8_t *p = data + PT_KIT_HEADER_BYTES + i * PT_KIT_ENTRY_BYTES;
    for (int k = 0; k < 16; k++) e->name[k] = (char)p[k];
    e->name[15] = 0;
    e->offset = pt_kit_rd32(p + 16);
    e->samples = pt_kit_rd32(p + 20);
    e->rate = pt_kit_rd32(p + 24);
    e->root = (int32_t)pt_kit_rd32(p + 28);
    e->loop_start = (int32_t)pt_kit_rd32(p + 32);
    e->loop_end = (int32_t)pt_kit_rd32(p + 36);
    e->choke = p[40];
    e->flags = p[41];
    e->pad[0] = p[42]; e->pad[1] = p[43];
    e->reserved = pt_kit_rd32(p + 44);
    if (e->rate < 1000 || e->rate > 192000) return -1;
    if (e->offset & 1) return -1;
    if ((uint64_t)e->offset + (uint64_t)e->samples * 2u > (uint64_t)len) return -1;
    return 0;
}

#endif
