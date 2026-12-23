/* Simulator: heap capabilities are ignored; everything comes from the host heap. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include <stdlib.h>
#include <stddef.h>
#define MALLOC_CAP_EXEC     (1 << 0)
#define MALLOC_CAP_32BIT    (1 << 1)
#define MALLOC_CAP_8BIT     (1 << 2)
#define MALLOC_CAP_DMA      (1 << 3)
#define MALLOC_CAP_SPIRAM   (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)
#define MALLOC_CAP_DEFAULT  (1 << 12)
#define heap_caps_malloc(size, caps)          malloc(size)
#define heap_caps_calloc(n, size, caps)       calloc((n), (size))
#define heap_caps_realloc(p, size, caps)      realloc((p), (size))
#define heap_caps_malloc_prefer(size, num, ...)      malloc(size)
#define heap_caps_realloc_prefer(p, size, num, ...)  realloc((p), (size))
#define heap_caps_free(p)                     free(p)
size_t heap_caps_get_free_size(unsigned caps);
size_t heap_caps_get_largest_free_block(unsigned caps);
size_t heap_caps_get_minimum_free_size(unsigned caps);
#define heap_caps_check_integrity_all(x)      1

#ifdef __cplusplus
}
#endif
