/* ESP32-P4 flash block-device partition configuration. */
#ifndef P4_FLASHDISK_PARTITIONS_H
#define P4_FLASHDISK_PARTITIONS_H

#include <stddef.h>
#include <stdint.h>

#define P4_FLASHDISK_MAX_UNITS 32
#define P4_FLASHDISK_BLOCK_SIZE 512U
#define P4_FLASHDISK_ERASE_SIZE 4096U

struct P4FlashDiskConfig
{
    uint8_t type, subtype;
    char label[17];
    uint32_t offset, length;
    int writable, bootpri;
};

struct P4FlashDiskExtent
{
    uint32_t base, size;
    int writable, bootpri;
};

/* A NULL configuration discovers whole type-0x41 partitions by subtype. */
int p4_flashdisk_resolve(const unsigned char *table, size_t table_size,
    uint32_t table_offset, uint32_t flash_size, uint32_t mapped_limit,
    int secure_mapping, const struct P4FlashDiskConfig *config,
    struct P4FlashDiskExtent *units, size_t count);

/* Resolve one unencrypted ESP-IDF data/NVS partition by its exact label. */
int p4_flashdisk_resolve_nvs(const unsigned char *table, size_t table_size,
    uint32_t table_offset, uint32_t flash_size, uint32_t mapped_limit,
    int secure_mapping, const char *label, int writable,
    struct P4FlashDiskExtent *region);

#endif
