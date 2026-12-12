/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * Portable strlcpy shim for the vendored ESP-IDF NVS source.
 */
#ifndef AROS_NVS_BSD_STRING_H
#define AROS_NVS_BSD_STRING_H

#include <stddef.h>
#include <string.h>

static inline size_t aros_nvs_strlcpy(char *destination, const char *source, size_t size)
{
    size_t source_length = strlen(source);
    if (size != 0) {
        size_t copy_length = source_length < size - 1 ? source_length : size - 1;
        memcpy(destination, source, copy_length);
        destination[copy_length] = '\0';
    }
    return source_length;
}

#define strlcpy aros_nvs_strlcpy

#endif
