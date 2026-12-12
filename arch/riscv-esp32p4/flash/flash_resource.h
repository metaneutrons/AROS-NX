/* Internal runtime interface of the ESP32-P4 flash provider. */
#ifndef P4_FLASH_RESOURCE_H
#define P4_FLASH_RESOURCE_H

#include <exec/nodes.h>
#include <exec/lists.h>
#include <exec/semaphores.h>
#include "../kernel/flashdisk_partitions.h"

struct FlashResource
{
    struct Node node;
    const struct P4FlashDiskExtent *(*unit)(unsigned long index);
    int (*read)(struct FlashResource *, ULONG unit, ULONG offset, void *dest, ULONG length);
    int (*write)(struct FlashResource *, ULONG unit, ULONG offset, const void *src,
                 ULONG length, ULONG *completed);
    struct SignalSemaphore lock;
    struct SignalSemaphore updateLock;
    /* Serializes NVS handles and each operation across independent sessions. */
    struct SignalSemaphore nvsLock;
    struct List nvsSessions;
    ULONG scratch[P4_FLASHDISK_ERASE_SIZE / sizeof(ULONG)];
};

#endif
