/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * Fallback heap API for IDF builds which enable the optional NVS SPIRAM allocator.
 */
#ifndef AROS_NVS_ESP_HEAP_CAPS_H
#define AROS_NVS_ESP_HEAP_CAPS_H

#include <stddef.h>
#include <stdlib.h>

#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_SPIRAM  0
#define MALLOC_CAP_INTERNAL 0

static inline void *heap_caps_malloc_prefer(size_t size, size_t count, ...)
{
    (void)count;
    return malloc(size);
}

static inline void heap_caps_free(void *ptr)
{
    free(ptr);
}

#endif
