/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* The built-in instruments (specs/files/instruments.md#built-in-instruments): the firmware's own
 * records, numbered F0-FF, payloads as a record in the flash would hold them. Made by
 * tools/pack.py --builtin into build/fw/gen/builtin.c. A cartridge is kept packed: its 10 bytes as they are, its
 * slots each its kind's commonest slot with the bytes that differ; bi_slot and bi_read give them back. */
#ifndef BUILTIN_H
#define BUILTIN_H
#include <stdint.h>

typedef struct {
    uint8_t kind, num, sub, ver;        /* as a record's header (specs/files/store.md#a-record) */
    uint32_t len;                       /* the payload's length */
    const uint8_t *data;                /* the payload; a packed one's (pk set): its first BI_HEAD bytes only */
    const struct builtin_pk *pk;        /* a packed cartridge's slots; 0: none, data is the whole payload */
} builtin_rec_t;
typedef struct builtin_pk {
    const uint8_t *pk;                  /* each slot a mask, a bit a byte (set: the byte follows, else tmpl's), then
                                         * those bytes */
    const uint16_t *at;                 /* where each slot starts in pk (no walk past the slots before it: their
                                         * masks, each in a flash line of its own, cost the sound a miss apiece) */
    const uint8_t *tmpl;                /* its kind's commonest slot */
    uint32_t sz;                        /* a slot's bytes */
} builtin_pk_t;

extern const builtin_rec_t builtin_recs[];
extern const int builtin_count;

#define BI_HEAD 10u                     /* a cartridge's bytes before its slots */
#define BI_SLOT_MAX 112u                /* the biggest slot (a DX7's) */

/* the bits set in a byte */
static inline uint32_t bi_pop8(uint32_t x)
{
    x = x - ((x >> 1) & 0x55u);
    x = (x & 0x33u) + ((x >> 2) & 0x33u);
    return (x + (x >> 4)) & 0x0Fu;
}

/* bytes from to from + n - 1 of slot s of a packed cartridge, each into out at its place in the slot (out: b->sz bytes,
 * the others left as they were: the sound's looks at a name or a LEVEL unpack those bytes only) */
static inline void bi_part(const builtin_rec_t *b, uint32_t s, uint32_t from, uint32_t n, uint8_t *out)
{
    const builtin_pk_t *k = b->pk;
    uint32_t mb = (k->sz + 7u) >> 3, i, m, end = from + n;
    const uint8_t *p = k->pk + k->at[s], *d = p + mb;
                                        /* (past the bytes before from that differ:) */
    for (m = 0; m < from >> 3; m++)
        d += bi_pop8(p[m]);
    d += bi_pop8(p[from >> 3] & ((1u << (from & 7u)) - 1u));
    for (i = from; i < end && (i & 7u); i++)
        out[i] = p[i >> 3] >> (i & 7u) & 1u ? *d++ : k->tmpl[i];
    for (; i + 8u <= end; i += 8u) {    /* (a mask byte at a time: ~14 instructions a byte the other way, at every note) */
        const uint8_t *t = k->tmpl + i;
        uint8_t *o = out + i;
        uint32_t x = p[i >> 3];
        if (!x) {
            o[0] = t[0]; o[1] = t[1]; o[2] = t[2]; o[3] = t[3]; o[4] = t[4]; o[5] = t[5]; o[6] = t[6]; o[7] = t[7];
            continue;
        }
        o[0] = x & 1u ? *d++ : t[0];
        o[1] = x & 2u ? *d++ : t[1];
        o[2] = x & 4u ? *d++ : t[2];
        o[3] = x & 8u ? *d++ : t[3];
        o[4] = x & 16u ? *d++ : t[4];
        o[5] = x & 32u ? *d++ : t[5];
        o[6] = x & 64u ? *d++ : t[6];
        o[7] = x & 128u ? *d++ : t[7];
    }
    for (; i < end; i++)
        out[i] = p[i >> 3] >> (i & 7u) & 1u ? *d++ : k->tmpl[i];
}

/* slot s of a packed cartridge into out (b->sz bytes) */
static inline void bi_slot(const builtin_rec_t *b, uint32_t s, uint8_t *out) { bi_part(b, s, 0, b->pk->sz, out); }

/* n bytes of its payload from off, as a record holds them */
static inline void bi_read(const builtin_rec_t *b, uint32_t off, uint8_t *dst, uint32_t n)
{
    uint8_t s[BI_SLOT_MAX];
    uint32_t i, at = ~0u;
    for (i = 0; i < n; i++, off++) {    /* (a byte at a time: seldom read, never in the sound's way) */
        if (!b->pk || off < BI_HEAD) {
            dst[i] = b->data[off];
            continue;
        }
        if ((off - BI_HEAD) / b->pk->sz != at)
            bi_slot(b, at = (off - BI_HEAD) / b->pk->sz, s);
        dst[i] = s[(off - BI_HEAD) % b->pk->sz];
    }
}

#endif
