/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Discover block units in the ESP-IDF partition table.
*/

#include "flashdisk_partitions.h"

#include <string.h>

#define ENTRY_SIZE 32U
#define ENCRYPTED 1U
#define READONLY 2U
#define AROS_DISK_TYPE 0x41U
#define ESP_DATA_TYPE 0x01U
#define ESP_NVS_SUBTYPE 0x02U

#ifndef P4_FLASHDISK_BOOTPRI
#define P4_FLASHDISK_BOOTPRI 5
#endif

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int overlaps(uint32_t base, uint32_t size, uint32_t other, uint32_t other_size)
{
    return base < other + other_size && other < base + size;
}

/* Validate all extents before enabling any unit. Overlapping records could
 * otherwise turn an apparently writable data partition into a boot write. */
static size_t partition_count(const unsigned char *table, size_t size,
                              uint32_t table_offset, uint32_t flash_size)
{
    size_t i, j;
    uint32_t first = table_offset + P4_FLASHDISK_ERASE_SIZE;

    for (i = 0; i < size / ENTRY_SIZE; i++)
    {
        const unsigned char *entry = table + i * ENTRY_SIZE;
        uint32_t base, length;

        if ((entry[0] == 0xeb && entry[1] == 0xeb) ||
            (entry[0] == 0xff && entry[1] == 0xff &&
             entry[2] == 0xff && entry[3] == 0xff))
            return i;
        if (entry[0] != 0xaa || entry[1] != 0x50)
            return 0;
        base = le32(entry + 4);
        length = le32(entry + 8);
        if (base < first || base >= flash_size || !length || length > flash_size - base)
            return 0;

        for (j = 0; j < i; j++)
        {
            const unsigned char *prev = table + j * ENTRY_SIZE;

            if (overlaps(base, length, le32(prev + 4), le32(prev + 8)) ||
                !memcmp(entry + 12, prev + 12, 16))
                return 0;
        }
    }
    return 0;
}

static struct P4FlashDiskExtent extent_for(const unsigned char *entry,
    uint32_t mapped_limit, uint32_t offset, uint32_t length, int writable, int bootpri)
{
    struct P4FlashDiskExtent result = {0};
    uint32_t base = le32(entry + 4), size = le32(entry + 8);
    uint32_t flags = le32(entry + 28);

    if ((flags & ~READONLY) || offset >= size || length > size - offset)
        return result;
    base += offset;
    size = length ? length : size - offset;
    if (base >= mapped_limit || size > mapped_limit - base ||
        (base | size) % P4_FLASHDISK_BLOCK_SIZE)
        return result;

    result.base = base;
    result.size = size;
    result.bootpri = bootpri;
    result.writable = writable && !(flags & READONLY) &&
        entry[2] >= AROS_DISK_TYPE && entry[2] < 0xff &&
        (base | size) % P4_FLASHDISK_ERASE_SIZE == 0;
    return result;
}

static struct P4FlashDiskExtent resolve_unit(const unsigned char *table,
    size_t entries, uint32_t mapped_limit, const struct P4FlashDiskConfig *config)
{
    if (config->label[0] && !config->label[16])
    {
        size_t i;
        for (i = 0; i < entries; i++)
        {
            const unsigned char *entry = table + i * ENTRY_SIZE;
            if (entry[2] == config->type && entry[3] == config->subtype &&
                !memcmp(entry + 12, config->label, 16))
                return extent_for(entry, mapped_limit, config->offset, config->length,
                                  config->writable, config->bootpri);
        }
    }
    return (struct P4FlashDiskExtent){0};
}

static int label_matches(const unsigned char *stored, const char *label)
{
    size_t i;

    if (!label || !label[0])
        return 0;
    for (i = 0; i < 16; i++)
    {
        unsigned char c = (unsigned char)label[i];

        if (c != stored[i])
            return 0;
        if (!c)
        {
            size_t j;
            for (j = i + 1; j < 16; j++)
                if (stored[j])
                    return 0;
            return 1;
        }
    }
    return label[16] == '\0';
}

static int valid_label_argument(const char *label)
{
    size_t i;

    if (!label)
        return 0;
    for (i = 0; i < 16; i++)
        if (!label[i])
            return i != 0;
    return label[16] == '\0';
}

int p4_flashdisk_resolve_nvs(const unsigned char *table, size_t table_size,
    uint32_t table_offset, uint32_t flash_size, uint32_t mapped_limit,
    int secure_mapping, const char *label, int writable,
    struct P4FlashDiskExtent *region)
{
    size_t entries, i;

    if (!region)
        return 0;
    memset(region, 0, sizeof(*region));
    if (!table || table_size > 0xc00 || table_size % ENTRY_SIZE ||
        secure_mapping || !mapped_limit || mapped_limit > flash_size ||
        table_offset > flash_size ||
        P4_FLASHDISK_ERASE_SIZE > flash_size - table_offset ||
        !valid_label_argument(label))
        return 0;

    entries = partition_count(table, table_size, table_offset, flash_size);
    if (!entries)
        return 0;

    for (i = 0; i < entries; i++)
    {
        const unsigned char *entry = table + i * ENTRY_SIZE;
        uint32_t base, size, flags;

        if (entry[2] != ESP_DATA_TYPE || entry[3] != ESP_NVS_SUBTYPE ||
            !label_matches(entry + 12, label))
            continue;

        base = le32(entry + 4);
        size = le32(entry + 8);
        flags = le32(entry + 28);
        if ((flags & ENCRYPTED) || (flags & ~(ENCRYPTED | READONLY)) ||
            ((base | size) & (P4_FLASHDISK_ERASE_SIZE - 1)) ||
            base >= mapped_limit || size > mapped_limit - base ||
            (writable && (flags & READONLY)))
            return 0;

        region->base = base;
        region->size = size;
        region->writable = writable && !(flags & READONLY);
        return 1;
    }
    return 0;
}

static int discover_units(const unsigned char *table, size_t entries,
    uint32_t mapped_limit, struct P4FlashDiskExtent *units, size_t count)
{
    uint32_t seen = 0;
    size_t i;
    for (i = 0; i < entries; i++)
    {
        const unsigned char *entry = table + i * ENTRY_SIZE;
        unsigned int unit = entry[3];
        int bootpri = 128;

        if (entry[2] != AROS_DISK_TYPE || unit >= count)
            continue;
        if (seen & (UINT32_C(1) << unit))
        {
            memset(units, 0, count * sizeof(*units));
            return 0;
        }
        seen |= UINT32_C(1) << unit;
        if (unit == 0) bootpri = P4_FLASHDISK_BOOTPRI;
        if (unit == 1) bootpri = -128;
        units[unit] = extent_for(entry, mapped_limit, 0, 0, unit != 0, bootpri);
    }
    return 1;
}

int p4_flashdisk_resolve(const unsigned char *table, size_t table_size,
    uint32_t table_offset, uint32_t flash_size, uint32_t mapped_limit,
    int secure_mapping, const struct P4FlashDiskConfig *config,
    struct P4FlashDiskExtent *units, size_t count)
{
    unsigned char conflicts[P4_FLASHDISK_MAX_UNITS] = {0};
    size_t entries, i, j;

    if (!units || count > P4_FLASHDISK_MAX_UNITS)
        return 0;
    memset(units, 0, count * sizeof(*units));
    if (!table || table_size > 0xc00 || table_size % ENTRY_SIZE ||
        secure_mapping || !mapped_limit || mapped_limit > flash_size ||
        table_offset > flash_size || P4_FLASHDISK_ERASE_SIZE > flash_size - table_offset)
        return 0;

    entries = partition_count(table, table_size, table_offset, flash_size);
    if (!entries)
        return 0;
    if (!config)
        return discover_units(table, entries, mapped_limit, units, count);
    for (i = 0; i < count; i++)
    {
        units[i] = resolve_unit(table, entries, mapped_limit, &config[i]);
        for (j = 0; j < i; j++)
        {
            if (units[i].size && units[j].size &&
                overlaps(units[i].base, units[i].size, units[j].base, units[j].size))
                conflicts[i] = conflicts[j] = 1;
        }
    }
    for (i = 0; i < count; i++)
        if (conflicts[i])
            units[i] = (struct P4FlashDiskExtent){0};
    return 1;
}
