#ifndef AROS_NVS_PLATFORM_H
#define AROS_NVS_PLATFORM_H

#include "nvs_backend.h"

/* Default the partition when label is NULL. */
enum NvsResult nvs_platform_open(const char *label, int writable,
                                 struct NvsIo *io);
void nvs_platform_close(struct NvsIo *io);

#endif
