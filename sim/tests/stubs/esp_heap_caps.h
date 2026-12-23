#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_INTERNAL 0
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_calloc(n, sz, caps) calloc((n), (sz))
