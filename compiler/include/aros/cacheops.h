#ifndef AROS_CACHEOPS_H
#define AROS_CACHEOPS_H

/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Optional platform cache maintenance contract behind KATTR_CacheOps
    Lang: english
*/

/*
 * On a platform whose bus masters (SD host, display DMA) do not see the
 * CPU caches, and whose cache maintenance is a shared unit that two CPUs
 * must not drive at once, the platform owns that maintenance. A driver
 * calls it through this table instead of driving the unit itself, so that
 * its calls and the kernel's are serialized across CPUs.
 *
 * Both calls round the range out to whole cache lines and take the table
 * they were found in as their first argument. Task and interrupt context.
 */

#include <exec/types.h>

#define KRN_CACHE_OPS_VERSION 1

struct KrnCacheOps
{
    ULONG version;          /* KRN_CACHE_OPS_VERSION */

    /* Write the range's dirty lines to memory and keep them valid: for a
       buffer or descriptor that a bus master is about to read. */
    VOID (*writeback_range)(struct KrnCacheOps *ops, APTR address,
                            IPTR length);

    /* Drop the range's lines without writing them back: for a buffer or
       descriptor that a bus master has just written. */
    VOID (*invalidate_range)(struct KrnCacheOps *ops, APTR address,
                             IPTR length);
};

#endif /* AROS_CACHEOPS_H */
