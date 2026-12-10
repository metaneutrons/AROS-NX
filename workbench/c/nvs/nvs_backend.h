/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Platform-neutral NVS command backend and partition I/O.
*/

#ifndef AROS_NVS_BACKEND_H
#define AROS_NVS_BACKEND_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct NvsIo
{
    void *context;
    size_t size;
    int writable;
    int (*read)(void *context, size_t offset, void *data, size_t size);
    int (*program)(void *context, size_t offset, const void *data, size_t size);
    int (*erase)(void *context, size_t offset, size_t size);
};

enum NvsResult
{
    NVS_OK,
    NVS_INVALID,
    NVS_NOT_FOUND,
    NVS_WRONG_TYPE,
    NVS_TOO_SMALL,
    NVS_READ_ONLY,
    NVS_NO_SPACE,
    NVS_NO_MEMORY,
    NVS_IO_ERROR,
    NVS_UNSUPPORTED
};

enum NvsType
{
    AROS_NVS_STRING,
    AROS_NVS_BLOB,
    AROS_NVS_OTHER
};

struct NvsStore;
typedef void (*NvsVisit)(void *context, const char *key, enum NvsType type);

enum NvsResult aros_nvs_open(const struct NvsIo *io, const char *name,
                        struct NvsStore **store);
void aros_nvs_close(struct NvsStore *store);
enum NvsResult aros_nvs_list(struct NvsStore *store, NvsVisit visit, void *context);
/* Pass NULL as data to query the required size. A string includes its NUL. */
enum NvsResult aros_nvs_get(struct NvsStore *store, const char *key, enum NvsType *type,
                       void *data, size_t *size);
enum NvsResult aros_nvs_set(struct NvsStore *store, const char *key, enum NvsType type,
                       const void *data, size_t size);
enum NvsResult aros_nvs_delete(struct NvsStore *store, const char *key);

#ifdef __cplusplus
}
#endif

#endif
