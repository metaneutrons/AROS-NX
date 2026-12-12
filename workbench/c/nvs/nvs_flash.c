/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Bind the NVS command to an AROS flash.resource partition.
*/

#include <exec/execbase.h>
#include <exec/resident.h>
#include <proto/exec.h>
#include <resources/flash.h>
#include <defines/flash.h>
#include "nvs_platform.h"

static APTR FlashBase;

static int flash_read(void *context, size_t offset, void *data, size_t size)
{
    LONG actual = FlashReadNvs(context, offset, data, size);

    return actual >= 0 && (size_t)actual == size;
}

static int flash_program(void *context, size_t offset, const void *data, size_t size)
{
    LONG actual = FlashProgramNvs(context, offset, data, size);

    return actual >= 0 && (size_t)actual == size;
}

static int flash_erase(void *context, size_t offset, size_t size)
{
    LONG actual = FlashEraseNvs(context, offset, size);

    return actual >= 0 && (size_t)actual == size;
}

enum NvsResult nvs_platform_open(const char *label, int writable, struct NvsIo *io)
{
    const struct Resident *resident = FindResident((CONST_STRPTR)"flash.resource");
    ULONG bytes;
    APTR region;

    if (!resident || resident->rt_Type != NT_RESOURCE ||
        resident->rt_Version < FLASH_NVS_API_VERSION)
        return NVS_UNSUPPORTED;
    FlashBase = OpenResource((CONST_STRPTR)"flash.resource");
    if (!FlashBase)
        return NVS_UNSUPPORTED;
    region = FlashOpenNvs((CONST_STRPTR)(label ? label : "nvs"), writable, &bytes);
    if (!region)
        return NVS_UNSUPPORTED;
    *io = (struct NvsIo) {region, bytes, writable,
                          flash_read, flash_program, flash_erase};
    return NVS_OK;
}

void nvs_platform_close(struct NvsIo *io)
{
    FlashCloseNvs(io->context);
}
