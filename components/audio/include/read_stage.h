#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// The next bytes a sample voice plays, copied from its buffers in PSRAM to internal RAM by a task below the
// audio task and on its core: read from PSRAM in the audio task, they made its blocks too long two octaves up.
// A piece is known by the sound's start (gen), the buffer's number since then (seq, 0: the first) and its place
// in the buffer. One that is not here is read from its buffer: slower, never wrong.
#define STAGE_SZ 1024
#define STAGE_N 8               // 8 KB a voice: 12 ms two octaves up

typedef struct { atomic_bool there; uint32_t gen, seq, piece; } stage_key_t;
typedef struct { stage_key_t key[STAGE_N]; uint8_t *data; } read_stage_t;      // data: STAGE_N * STAGE_SZ

static inline bool stage_has(const read_stage_t *s, uint32_t gen, uint32_t seq, uint32_t piece)
{
    const stage_key_t *k = &s->key[piece % STAGE_N];
    return atomic_load_explicit(&k->there, memory_order_acquire) && k->gen == gen && k->seq == seq && k->piece == piece;
}

// the audio task: the piece's bytes, or NULL
static inline const uint8_t *stage_get(const read_stage_t *s, uint32_t gen, uint32_t seq, uint32_t piece)
{
    return stage_has(s, gen, seq, piece) ? s->data + (piece % STAGE_N) * STAGE_SZ : NULL;
}

// the staging task: len bytes of it
static inline void stage_put(read_stage_t *s, uint32_t gen, uint32_t seq, uint32_t piece, const uint8_t *from, uint32_t len)
{
    stage_key_t *k = &s->key[piece % STAGE_N];
    atomic_store(&k->there, false);
    k->gen = gen;
    k->seq = seq;
    k->piece = piece;
    memcpy(s->data + (piece % STAGE_N) * STAGE_SZ, from, len);
    atomic_store_explicit(&k->there, true, memory_order_release);
}
