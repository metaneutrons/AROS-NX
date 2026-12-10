/* flash.resource synchronous A/B update and NVS ABI for ESP32-P4. */
#ifndef RESOURCES_FLASH_H
#define RESOURCES_FLASH_H

#include <exec/types.h>

#define FLASH_BOOT_API_VERSION 2
#define FLASH_NVS_API_VERSION 3
#define FLASH_NVS_PROGRAM_ALIGNMENT 4UL
#define FLASH_NVS_ERASE_SIZE 4096UL

/* NVS reads, programs and erases return the byte count; failures return -1.
 * Program offsets and lengths are four-byte aligned; erase offsets and lengths
 * are aligned to FLASH_NVS_ERASE_SIZE. A read-only open stays read-only even
 * when the partition itself permits writes. Only one handle per region may be
 * open at a time. */

#define P4FD_HEADER_BYTES 128
#define P4FD_ID_BYTES 32
#define P4FD_KERNEL_LIMIT 0x80000UL
#define P4FD_BSP_LIMIT 0x400000UL

#define P4FD_NEW       0
#define P4FD_PENDING   1
#define P4FD_VALID     2
#define P4FD_INVALID   3
#define P4FD_ABORTED   4

struct P4FlashDeployStatus
{
    ULONG slot;
    ULONG state;
    UBYTE id[P4FD_ID_BYTES];
};

struct P4FlashDeployImage
{
    const UBYTE *core;
    ULONG core_bytes;
    const UBYTE *bsp;
    ULONG bsp_bytes;
};

#endif
