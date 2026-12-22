// A file in memory in FatFS's place, for sampler_test.c: 32 bit frames, each its own number.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
typedef unsigned UINT;
typedef uint32_t DWORD, FSIZE_t;
typedef int FRESULT;
typedef struct { uint32_t p; DWORD *cltbl; } FIL;
#define FR_OK 0
#define FA_READ 1
#define CREATE_LINKMAP 0xffffffffu
extern int32_t *card_data;
extern uint32_t card_size, card_reads;
static inline FSIZE_t f_tell(FIL *f) { return f->p; }
static inline FRESULT f_lseek(FIL *f, FSIZE_t o)
{
    if (o != CREATE_LINKMAP) f->p = o > card_size ? card_size : o;
    return FR_OK;
}
static inline FRESULT f_read(FIL *f, void *b, UINT n, UINT *br)
{
    if (n > card_size - f->p) n = card_size - f->p;
    memcpy(b, (char *)card_data + f->p, n);
    f->p += n;
    *br = n;
    card_reads++;
    return FR_OK;
}
static inline FRESULT f_open(FIL *f, const char *name, int mode) { (void)name; (void)mode; f->p = 0; return FR_OK; }
static inline FRESULT f_close(FIL *f) { (void)f; return FR_OK; }
