/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Host tests for flashdisk unit resolution.
*/

#include "flashdisk_partitions.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void le32(unsigned char *p, uint32_t v)
{
    unsigned i;
    for (i = 0; i < 4; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static void entry(unsigned char *p, unsigned type, unsigned subtype,
                  const char *label, uint32_t base, uint32_t size, uint32_t flags)
{
    memset(p, 0, 32);
    p[0] = 0xaa;
    p[1] = 0x50;
    p[2] = type;
    p[3] = subtype;
    memcpy(p + 12, label, strlen(label));
    le32(p + 4, base);
    le32(p + 8, size);
    le32(p + 28, flags);
}

static int resolve(const unsigned char *table, size_t table_size, int encrypted,
                   const struct P4FlashDiskConfig *config,
                   struct P4FlashDiskExtent *units, size_t count)
{
    return p4_flashdisk_resolve(table, table_size,
        0x8000, 0x2000000, 0x1000000, encrypted, config, units, count);
}

#define TEST_TABLE_BYTES (64U * 32U)
#define TEST_TABLE_OFFSET 0x8000U
#define TEST_FLASH_16M 0x1000000U
#define TEST_FLASH_32M 0x2000000U
#define TEST_PARTITION_ENCRYPTED 1U
#define TEST_PARTITION_READONLY 2U

struct TestPartition
{
    unsigned type, subtype;
    const char *label;
    uint32_t base, size, flags;
};

static int resolve_runtime(const unsigned char *table, size_t table_size,
                           uint32_t flash_size, uint32_t mapped_limit,
                           int secure_mapping,
                           struct P4FlashDiskExtent units[P4_FLASHDISK_MAX_UNITS])
{
    return p4_flashdisk_resolve(table, table_size, TEST_TABLE_OFFSET,
        flash_size, mapped_limit, secure_mapping, NULL, units,
        P4_FLASHDISK_MAX_UNITS);
}

static size_t build_table(unsigned char *table, const struct TestPartition *parts,
                          size_t count, int reverse)
{
    size_t i;

    memset(table, 0xff, TEST_TABLE_BYTES);
    for (i = 0; i < count; i++)
    {
        const struct TestPartition *part = &parts[reverse ? count - 1 - i : i];
        entry(table + i * 32, part->type, part->subtype, part->label,
              part->base, part->size, part->flags);
    }
    return (count + 1) * 32;
}

static void assert_extent(const struct P4FlashDiskExtent *extent,
                          uint32_t base, uint32_t size,
                          int writable, int bootpri)
{
    assert(extent->base == base);
    assert(extent->size == size);
    assert(extent->writable == writable);
    assert(extent->bootpri == bootpri);
}

static void assert_absent(const struct P4FlashDiskExtent *extent)
{
    assert(!extent->base);
    assert(!extent->size);
    assert(!extent->writable);
    assert(!extent->bootpri);
}

static const struct TestPartition runtime_partitions[] = {
    {0x00, 0x00, "factory",  0x10000, 0x1000, 0},
    {0x00, 0x10, "ota_0",    0x11000, 0x1000, 0},
    {0x01, 0x02, "nvs",      0x12000, 0x1000, 0},
    {0x40, 0x00, "bsp",      0x13000, 0x1000, 0},
    {0x42, 0x04, "other",    0x14000, 0x1000, 0},
    {0x41, 0x00, "arosdisk", 0x20000, 0x2000, 0},
    {0x41, 0x01, "arosenv",  0x24000, 0x2000, 0},
    {0x41, 0x02, "readonly", 0x28000, 0x2000, TEST_PARTITION_READONLY},
    {0x41, 0x03, "encrypted",0x2c000, 0x2000, TEST_PARTITION_ENCRYPTED},
    {0x41, 0x05, "unit5",    0x34000, 0x2000, 0},
    {0x41, 0x1f, "unit31",   0x38000, 0x2000, 0},
};

static void test_runtime_discovery(void)
{
    unsigned char table[TEST_TABLE_BYTES];
    struct P4FlashDiskExtent units[P4_FLASHDISK_MAX_UNITS];
    struct P4FlashDiskExtent reordered[P4_FLASHDISK_MAX_UNITS];
    size_t table_size;
    unsigned i;

    table_size = build_table(table, runtime_partitions,
        sizeof(runtime_partitions) / sizeof(runtime_partitions[0]), 0);
    assert(resolve_runtime(table, table_size, TEST_FLASH_32M,
                           TEST_FLASH_16M, 0, units));

    /* Unit 0 is the read-only system volume; unit 1 is ENVARC:. */
    assert_extent(&units[0], 0x20000, 0x2000, 0, 5);
    assert_extent(&units[1], 0x24000, 0x2000, 1, -128);
    assert_extent(&units[2], 0x28000, 0x2000, 0, 128);
    assert_absent(&units[3]); /* Encrypted partition. */
    assert_absent(&units[4]); /* The 0x42 partition is not a flashdisk unit. */
    assert_extent(&units[5], 0x34000, 0x2000, 1, 128);
    for (i = 6; i < 31; i++)
        assert_absent(&units[i]);
    assert_extent(&units[31], 0x38000, 0x2000, 1, 128);

    table_size = build_table(table, runtime_partitions,
        sizeof(runtime_partitions) / sizeof(runtime_partitions[0]), 1);
    assert(resolve_runtime(table, table_size, TEST_FLASH_32M,
                           TEST_FLASH_16M, 0, reordered));
    assert(memcmp(units, reordered, sizeof(units)) == 0);
}

static void test_duplicate_and_overlapping_partitions(void)
{
    unsigned char table[TEST_TABLE_BYTES];
    struct P4FlashDiskExtent units[P4_FLASHDISK_MAX_UNITS];
    size_t count = sizeof(runtime_partitions) / sizeof(runtime_partitions[0]);
    size_t table_size, i;

    table_size = build_table(table, runtime_partitions, count, 0);
    entry(table + count * 32, 0x41, 0, "duplicate", 0x40000, 0x2000, 0);
    table_size += 32;
    assert(!resolve_runtime(table, table_size, TEST_FLASH_32M,
                            TEST_FLASH_16M, 0, units));
    for (i = 0; i < P4_FLASHDISK_MAX_UNITS; i++)
        assert_absent(&units[i]);

    table_size = build_table(table, runtime_partitions, count, 0);
    /* Make a non-flashdisk record overlap unit 0: the whole table is invalid. */
    le32(table + 4 * 32 + 4, 0x20000);
    le32(table + 4 * 32 + 8, 0x1000);
    assert(!resolve_runtime(table, table_size, TEST_FLASH_32M,
                            TEST_FLASH_16M, 0, units));
    for (i = 0; i < P4_FLASHDISK_MAX_UNITS; i++)
        assert_absent(&units[i]);
}

static void test_flash_capacities_and_mapping_limit(void)
{
    static const uint32_t capacities[] = {0x800000, 0x1000000, 0x2000000};
    unsigned char table[TEST_TABLE_BYTES];
    struct P4FlashDiskExtent units[P4_FLASHDISK_MAX_UNITS];
    size_t i;

    for (i = 0; i < sizeof(capacities) / sizeof(capacities[0]); i++)
    {
        uint32_t flash_size = capacities[i];
        uint32_t mapped_limit = flash_size < TEST_FLASH_16M ?
            flash_size : TEST_FLASH_16M;
        uint32_t high_base = flash_size > TEST_FLASH_16M ?
            0x1400000 : flash_size - 0x1000;
        size_t table_size;

        memset(table, 0xff, sizeof(table));
        entry(table + 0 * 32, 0x41, 0, "unit0", 0x10000, 0x1000, 0);
        entry(table + 1 * 32, 0x41, 1, "unit1", 0x20000, 0x1000, 0);
        entry(table + 2 * 32, 0x41, 2, "high", high_base, 0x1000, 0);
        table_size = 4 * 32;

        assert(resolve_runtime(table, table_size, flash_size,
                               mapped_limit, 0, units));
        assert_extent(&units[0], 0x10000, 0x1000, 0, 5);
        assert_extent(&units[1], 0x20000, 0x1000, 1, -128);
        if (high_base < mapped_limit)
            assert_extent(&units[2], high_base, 0x1000, 1, 128);
        else
            assert_absent(&units[2]);

        if (flash_size == TEST_FLASH_32M)
        {
            /* The flash can hold this unit, but a 16 MiB map cannot expose it. */
            assert_absent(&units[2]);
            assert(resolve_runtime(table, table_size, flash_size,
                                   flash_size, 0, units));
            assert_extent(&units[2], high_base, 0x1000, 1, 128);
        }
    }
}

static void test_legacy_16m_layout(void)
{
    static const struct TestPartition legacy[] = {
        {0x01, 0x02, "nvs",      0x009000, 0x006000, 0},
        {0x01, 0x04, "nvs_key",  0x00f000, 0x001000, 0},
        {0x01, 0x05, "phy_init", 0x012000, 0x001000, 0},
        {0x00, 0x00, "factory",  0x020000, 0x100000, 0},
        {0x40, 0x00, "arosbsp",  0x120000, 0x400000, 0},
        {0x41, 0x00, "arosdisk", 0x520000, 0xa60000, 0},
        {0x41, 0x01, "arosenv",  0xf80000, 0x080000, 0},
    };
    unsigned char table[TEST_TABLE_BYTES];
    struct P4FlashDiskExtent units[P4_FLASHDISK_MAX_UNITS];
    size_t table_size;
    unsigned i;

    table_size = build_table(table, legacy,
        sizeof(legacy) / sizeof(legacy[0]), 0);
    assert(resolve_runtime(table, table_size, TEST_FLASH_16M,
                           TEST_FLASH_16M, 0, units));
    assert_extent(&units[0], 0x520000, 0xa60000, 0, 5);
    assert_extent(&units[1], 0xf80000, 0x080000, 1, -128);
    for (i = 2; i < P4_FLASHDISK_MAX_UNITS; i++)
        assert_absent(&units[i]);
}

static void test_nvs_resolution(void)
{
    static const struct TestPartition parts[] = {
        {0x01, 0x02, "nvs",         0x09000, 0x06000, 0},
        {0x01, 0x02, "readonly_nvs",0x0f000, 0x04000, TEST_PARTITION_READONLY},
        {0x01, 0x02, "encrypted",   0x13000, 0x04000, TEST_PARTITION_ENCRYPTED},
        {0x01, 0x01, "ota",         0x17000, 0x04000, 0},
        {0x01, 0x02, "unaligned",   0x1b000, 0x04800, 0},
        {0x02, 0x02, "wrong_type",  0x20000, 0x04000, 0},
        {0x01, 0x02, "above_map",   0x1000000, 0x001000, 0},
        {0x01, 0x02, "unknown_flag",0x24000, 0x04000, 4},
    };
    unsigned char table[TEST_TABLE_BYTES];
    struct P4FlashDiskExtent region;
    size_t table_size;

    table_size = build_table(table, parts,
        sizeof(parts) / sizeof(parts[0]), 0);
    assert(p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "nvs", 0, &region));
    assert_extent(&region, 0x09000, 0x06000, 0, 0);
    assert(p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "nvs", 1, &region));
    assert_extent(&region, 0x09000, 0x06000, 1, 0);

    assert(p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "readonly_nvs", 0, &region));
    assert_extent(&region, 0x0f000, 0x04000, 0, 0);
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "readonly_nvs", 1, &region));
    assert_absent(&region);

    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "encrypted", 0, &region));
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 1, "nvs", 0, &region));
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "ota", 0, &region));
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "wrong_type", 0, &region));
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "unaligned", 0, &region));
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "above_map", 0, &region));
    assert(p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_32M, 0, "above_map", 0, &region));
    assert_extent(&region, 0x1000000, 0x001000, 0, 0);
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "unknown_flag", 0, &region));
    assert(!p4_flashdisk_resolve_nvs(table, table_size, TEST_TABLE_OFFSET,
        TEST_FLASH_32M, TEST_FLASH_16M, 0, "", 0, &region));
}

static void test_recovery_layout(void)
{
    static const struct TestPartition parts[] = {
        {0x01, 0x02, "nvs",      0x021000, 0x006000, 0},
        {0x01, 0x00, "otadata",  0x028000, 0x002000, 0},
        {0x00, 0x10, "ota_0",    0x040000, 0x500000, 0},
        {0x00, 0x11, "ota_1",    0x540000, 0x500000, 0},
        {0x41, 0x00, "recovery", 0xa40000, 0x5c0000, TEST_PARTITION_READONLY},
    };
    unsigned char table[TEST_TABLE_BYTES];
    struct P4FlashDiskExtent units[P4_FLASHDISK_MAX_UNITS];
    struct P4FlashDiskExtent nvs;
    size_t size = build_table(table, parts, sizeof(parts) / sizeof(parts[0]), 0);

    assert(p4_flashdisk_resolve(table, size, 0x20000, TEST_FLASH_16M,
        TEST_FLASH_16M, 0, NULL, units, P4_FLASHDISK_MAX_UNITS));
    assert(units[0].base == 0xa40000 && units[0].size == 0x5c0000);
    assert(!units[0].writable && units[0].bootpri > -128);
    for (size_t i = 1; i < P4_FLASHDISK_MAX_UNITS; i++)
        assert_absent(&units[i]);

    assert(p4_flashdisk_resolve_nvs(table, size, 0x20000, TEST_FLASH_16M,
        TEST_FLASH_16M, 0, "nvs", 1, &nvs));
    assert_extent(&nvs, 0x21000, 0x6000, 1, 0);
    assert(!p4_flashdisk_resolve_nvs(table, size, 0x20000, TEST_FLASH_16M,
        TEST_FLASH_16M, 0, "recovery", 1, &nvs));
}

int main(void)
{
    unsigned char table[32 * 7];
    struct P4FlashDiskExtent units[7];
    struct P4FlashDiskConfig config[7] = {
        {0x42, 1, "test", 0, 0, 1, 128},
        {0x42, 1, "test", 0, 0, 0, 128},
        {0x42, 0, "test", 0, 0, 0, 128},
        {0x42, 2, "guard", 0, 0, 1, -128},
        {0x40, 0, "bsp", 0x2000, 0x1000, 1, 5},
        {0x42, 3, "high", 0, 0, 1, 128},
        {0x42, 4, "private", 0, 0, 1, 128},
    };

    test_runtime_discovery();
    test_duplicate_and_overlapping_partitions();
    test_flash_capacities_and_mapping_limit();
    test_legacy_16m_layout();
    test_nvs_resolution();
    test_recovery_layout();

    memset(table, 0xff, sizeof(table));
    entry(table + 0 * 32, 0, 0, "factory", 0x20000, 0x80000, 0);
    entry(table + 1 * 32, 0x40, 0, "bsp", 0xa0000, 0x4000, 0);
    entry(table + 2 * 32, 0x42, 1, "test", 0xa4000, 0x4000, 0);
    entry(table + 3 * 32, 0x42, 2, "guard", 0xa8000, 0x4000, 2);
    entry(table + 4 * 32, 0x42, 3, "high", 0x1000000, 0x4000, 0);
    entry(table + 5 * 32, 0x42, 4, "private", 0xac000, 0x4000, 1);

    assert(resolve(table, sizeof(table), 0, config, units, 7));
    assert(!units[0].size && !units[1].size && !units[2].size);
    assert(units[3].size == 0x4000 && !units[3].writable);
    assert(units[4].base == 0xa2000 && units[4].size == 0x1000 && !units[4].writable);
    assert(!units[5].size && !units[6].size);

    config[0].length = 0x2000;
    config[1].offset = 0x2000;
    assert(resolve(table, sizeof(table), 0, config, units, 7));
    assert(units[0].base == 0xa4000 && units[0].size == 0x2000 && units[0].writable);
    assert(units[1].base == 0xa6000 && units[1].size == 0x2000 && !units[1].writable);
    config[1].writable = 1;
    assert(resolve(table, sizeof(table), 0, config, units, 2));
    assert(units[0].writable && units[1].writable);
    config[0].offset = 0x200;
    assert(resolve(table, sizeof(table), 0, config, units, 1));
    assert(units[0].base == 0xa4200 && !units[0].writable);
    config[0].length = UINT32_MAX;
    assert(resolve(table, sizeof(table), 0, config, units, 1) && !units[0].size);

    assert(!resolve(table, sizeof(table), 1, config, units, 7));
    assert(!resolve(table, sizeof(table) - 32, 0, config, units, 7));
    le32(table + 3 * 32 + 4, 0xa7000);
    assert(!resolve(table, sizeof(table), 0, config, units, 7));

    puts("Flashdisk partition tests passed.");
    return 0;
}
