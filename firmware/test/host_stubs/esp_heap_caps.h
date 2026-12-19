#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define MALLOC_CAP_SPIRAM   1u
#define MALLOC_CAP_INTERNAL 2u
#define MALLOC_CAP_8BIT     4u
#define MALLOC_CAP_DMA      8u

static inline void *heap_caps_malloc(size_t size, unsigned caps)
{ (void)caps; return malloc(size); }
static inline void *heap_caps_calloc(size_t n, size_t size, unsigned caps)
{ (void)caps; return calloc(n, size); }
static inline void heap_caps_free(void *ptr) { free(ptr); }
static inline size_t heap_caps_get_free_size(unsigned caps)
{ (void)caps; return SIZE_MAX; }
static inline size_t heap_caps_get_largest_free_block(unsigned caps)
{ (void)caps; return SIZE_MAX; }
