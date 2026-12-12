/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: ESP32-P4 combined-image OTA selection and FlashDeploy updates.
*/

#include <inttypes.h>
#include <string.h>

#include "hardware.h"
#include "kernel_intern.h"
#include "../tools/flashdeploy_protocol.h"

#ifdef P4_FLASH_LAYOUT_AB

#define SECTOR 4096UL
#define OTA_RECORD_BYTES 32
#define ESP_IMAGE_CHECKSUM_INIT 0xef
#define ESP_IMAGE_SHA_BYTES 32
#define ESP_IMAGE_CHECK_CHUNK 512

/* ESP32-P4 pre-v3 ROM SHA-256 ABI, also used by the reviewed BSP verifier. */
#define ROM_SHA_ENABLE  0x4fc00614UL
#define ROM_SHA_DISABLE 0x4fc00618UL
#define ROM_SHA_INIT    0x4fc00620UL
#define ROM_SHA_UPDATE  0x4fc0062cUL
#define ROM_SHA_FINISH  0x4fc00630UL
#define ROM_SHA2_256    2

struct RomSHAContext
{
    _Bool start;
    _Bool in_hardware;
    int type;
    uint32_t state[16];
    uint8_t buffer[128];
    uint32_t total_bits[4];
};

struct OtaRecord
{
    ULONG seq;
    ULONG state;
};

struct EspImageSource
{
    const UBYTE *data;
    ULONG flash_offset;
};

static struct P4ABLayout slots;
static struct P4FlashDeployStatus running;
static int ready;

/* The runtime update session owns this staging buffer. */
static UBYTE sector[SECTOR];

static ULONG read_le32(const UBYTE *bytes)
{
    return (ULONG)bytes[0] | (ULONG)bytes[1] << 8 |
           (ULONG)bytes[2] << 16 | (ULONG)bytes[3] << 24;
}

static UWORD read_le16(const UBYTE *bytes)
{
    return (UWORD)bytes[0] | (UWORD)bytes[1] << 8;
}

static void write_le32(UBYTE *bytes, ULONG value)
{
    unsigned i;
    for (i = 0; i < 4; ++i)
        bytes[i] = (UBYTE)(value >> (i * 8));
}

static int sha256_matches(const void *data, ULONG size, const UBYTE expected[32])
{
    struct RomSHAContext ctx;
    _Alignas(4) UBYTE digest[32];
    int status;

    ((void (*)(void))ROM_SHA_ENABLE)();
    status = ((int (*)(struct RomSHAContext *, int))ROM_SHA_INIT)(&ctx, ROM_SHA2_256);
    if (status == 0)
    {
        ((void (*)(struct RomSHAContext *, const void *, uint32_t, _Bool))ROM_SHA_UPDATE)
            (&ctx, data, size, 0);
        status = ((int (*)(struct RomSHAContext *, UBYTE *))ROM_SHA_FINISH)(&ctx, digest);
    }
    ((void (*)(void))ROM_SHA_DISABLE)();
    return status == 0 && memcmp(digest, expected, sizeof(digest)) == 0;
}

static int esp_image_copy(const struct EspImageSource *source, ULONG available,
                          ULONG offset, void *target, ULONG bytes)
{
    if (!source || !target || !bytes || offset > available || bytes > available - offset)
        return 0;
    if (source->data)
    {
        memcpy(target, source->data + offset, bytes);
        return 1;
    }
    return krnP4FlashCopy(source->flash_offset + offset, target, bytes);
}

/* Check the ESP image header and bounded segment offsets. Uploads also verify
 * the checksum and SHA; at boot the ESP-IDF bootloader has already verified
 * those bytes, so only the trailer ID is read from flash. */
static int esp_image_info(const struct EspImageSource *source, ULONG capacity,
                          int exact_length, int validate_full, ULONG *image_bytes,
                          UBYTE digest[32])
{
    UBYTE header[P4FD_ESP_IMAGE_HEADER_BYTES];
    UBYTE segment[P4FD_ESP_IMAGE_SEGMENT_HEADER_BYTES];
    _Alignas(4) UBYTE buffer[ESP_IMAGE_CHECK_CHUNK];
    UBYTE checksum = ESP_IMAGE_CHECKSUM_INIT;
    UBYTE stored_checksum;
    ULONG cursor = sizeof(header);
    ULONG image_end;
    unsigned i;

    if (!source || !image_bytes || !digest ||
        capacity < sizeof(header) + sizeof(segment) + 1 + ESP_IMAGE_SHA_BYTES ||
        !esp_image_copy(source, capacity, 0, header, sizeof(header)) ||
        header[0] != 0xe9 || !header[1] || header[1] > P4FD_ESP_IMAGE_MAX_SEGMENTS ||
        read_le16(header + 12) != P4FD_ESP_CHIP_ID || header[23] != 1)
        return 0;

    for (i = 0; i < header[1]; ++i)
    {
        ULONG length, position, remaining;

        if (cursor > capacity || capacity - cursor < sizeof(segment) ||
            !esp_image_copy(source, capacity, cursor, segment, sizeof(segment)))
            return 0;
        length = read_le32(segment + 4);
        if (!length || length > capacity - cursor - sizeof(segment))
            return 0;
        position = cursor + sizeof(segment);
        remaining = validate_full ? length : 0;
        while (remaining)
        {
            ULONG count = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
            ULONG j;

            if (!esp_image_copy(source, capacity, position, buffer, count))
                return 0;
            for (j = 0; j < count; ++j)
                checksum ^= buffer[j];
            position += count;
            remaining -= count;
        }
        if (!validate_full)
            position += length;
        cursor = position;
    }

    if (cursor > ~0UL - 16)
        return 0;
    image_end = (cursor + 1 + 15) & ~15UL;
    if (image_end > capacity || !image_end ||
        capacity - image_end < ESP_IMAGE_SHA_BYTES ||
        (exact_length && image_end + ESP_IMAGE_SHA_BYTES != capacity) ||
        !esp_image_copy(source, capacity, image_end, digest, ESP_IMAGE_SHA_BYTES))
        return 0;

    if (validate_full &&
        (!esp_image_copy(source, capacity, image_end - 1, &stored_checksum, 1) ||
         stored_checksum != checksum))
        return 0;
    if (validate_full && source->data)
    {
        if (!sha256_matches(source->data, image_end, digest))
            return 0;
    }
    else if (validate_full)
        return 0;

    *image_bytes = image_end + ESP_IMAGE_SHA_BYTES;
    return 1;
}

/* bootloader_common_ota_select_crc: esp_rom_crc32_le(~0, seq, 4).
 * The ROM complements its initial and final values. */
static ULONG ota_crc(const UBYTE *bytes)
{
    ULONG crc = 0;
    unsigned i, bit;

    for (i = 0; i < 4; ++i)
    {
        crc ^= bytes[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320UL : 0);
    }
    return ~crc;
}

/* Return the newest bootable record. CRC-invalid and aborted records do
 * not supersede the confirmed copy in the other sector. */
static int read_ota(struct OtaRecord records[2])
{
    unsigned i;
    int latest = -1;

    for (i = 0; i < 2; ++i)
    {
        UBYTE bytes[OTA_RECORD_BYTES];

        if (!krnP4FlashCopy(P4_BOARD_OTADATA_OFFSET + i * SECTOR, bytes, sizeof(bytes)))
            return -1;
        records[i].seq = read_le32(bytes);
        records[i].state = read_le32(bytes + 24);
        if (!records[i].seq || records[i].seq == 0xffffffffUL ||
            read_le32(bytes + 28) != ota_crc(bytes))
            records[i].seq = 0;
        if (records[i].seq && records[i].state <= P4FD_VALID &&
            (latest < 0 || records[i].seq > records[latest].seq))
            latest = i;
    }
    return latest;
}

static int write_ota(const struct P4UpdateWriter *writer, unsigned index, ULONG seq, ULONG state)
{
    memset(sector, 0xff, SECTOR);
    write_le32(sector, seq);
    write_le32(sector + 24, state);
    write_le32(sector + 28, ota_crc(sector));
    return writer->sector(writer->context, P4_BOARD_OTADATA_OFFSET + index * SECTOR, sector);
}

static int program_image(const struct P4UpdateWriter *writer, const struct P4ABExtent *extent,
                         const UBYTE *image, ULONG size)
{
    ULONG offset;

    for (offset = 0; offset < size; offset += SECTOR)
    {
        ULONG left = size - offset;
        ULONG count = left < SECTOR ? left : SECTOR;

        memcpy(sector, image + offset, count);
        memset(sector + count, 0xff, SECTOR - count);
        if (!writer->sector(writer->context, extent->offset + offset, sector))
            return 0;
    }
    return 1;
}

int krnP4OtaBoot(const struct P4ABLayout *layout)
{
    struct OtaRecord records[2];
    struct EspImageSource source;
    ULONG image_bytes;
    int latest;

    ready = 0;
    if (!layout || layout->active_slot > 1 ||
        layout->app[layout->active_slot].size > P4FD_APP_LIMIT ||
        layout->app[layout->active_slot].size < 24 + 8 + 1 + ESP_IMAGE_SHA_BYTES)
        return 0;

    latest = read_ota(records);
    source.data = NULL;
    source.flash_offset = layout->app[layout->active_slot].offset;
    if (latest < 0 || ((records[latest].seq - 1) & 1) != layout->active_slot ||
        records[latest].state == P4FD_NEW ||
        !esp_image_info(&source, layout->app[layout->active_slot].size, 0, 0,
                        &image_bytes, running.id))
        return 0;
    if (image_bytes > layout->app[layout->active_slot].size)
        return 0;

    slots = *layout;
    running.slot = slots.active_slot;
    running.state = records[latest].state;
    if (running.state == P4FD_PENDING)
    {
        /* The second stage left the independent low-power watchdog armed.
         * It still resets a healthy kernel whose network never comes up. */
        if (!platform_boot_watchdog_armed())
            return 0;
        krnP4PutStr("[ab] trial boot; awaiting FlashDeploy confirmation\n");
    }
    else
        platform_boot_watchdog_off();
    ready = 1;
    return 1;
}

/*
 * krnP4ABBoot() owns the trial: the watchdog canary confirms it through
 * krnP4ABConfirm() once cold start is through. Read the state back from
 * otadata rather than trusting what was found at boot.
 */
static void refresh_running(void)
{
    struct OtaRecord records[2];
    int latest = read_ota(records);

    if (latest >= 0 && ((records[latest].seq - 1) & 1) == slots.active_slot)
        running.state = records[latest].state;
}

int krnP4OtaStatus(struct P4FlashDeployStatus *status)
{
    if (!ready || !status)
        return 0;
    refresh_running();
    *status = running;
    return 1;
}

int krnP4OtaInstall(const struct P4FlashDeployImage *image, const struct P4UpdateWriter *writer)
{
    struct OtaRecord records[2];
    struct EspImageSource source;
    UBYTE digest[ESP_IMAGE_SHA_BYTES];
    ULONG image_bytes;
    unsigned target;
    ULONG seq;
    int latest;

    if (ready)
        refresh_running();
    if (!ready || running.state != P4FD_VALID || !image || !writer || !writer->sector ||
        !image->core || image->bsp || image->bsp_bytes || slots.active_slot > 1)
        return 0;
    target = 1U - slots.active_slot;
    if (image->core_bytes > P4FD_APP_LIMIT || image->core_bytes > slots.app[target].size)
        return 0;

    source.data = image->core;
    source.flash_offset = 0;
    if (!esp_image_info(&source, image->core_bytes, 1, 1, &image_bytes, digest) ||
        image_bytes != image->core_bytes)
        return 0;

    latest = read_ota(records);
    if (latest < 0 || records[latest].state != P4FD_VALID ||
        ((records[latest].seq - 1) & 1) != slots.active_slot ||
        records[latest].seq >= 0xfffffffeUL)
        return 0;

    seq = records[latest].seq + 1;
    /* The complete app image is written and verified before the only change
     * in boot selection. Writing the OTA record last preserves the confirmed
     * entry in the other sector if any app sector fails. */
    return program_image(writer, &slots.app[target], image->core, image->core_bytes) &&
           write_ota(writer, 1U - latest, seq, P4FD_NEW);
}

/*
 * One writer for the trial's OTA record: a confirmation asked for here is
 * krnP4ABConfirm()'s, which the canary would otherwise do on its own. It
 * refuses until cold start has published the BSP's residents.
 */
int krnP4OtaConfirm(const UBYTE *id, const struct P4UpdateWriter *writer)
{
    if (!ready || !id || !writer || !writer->sector || memcmp(running.id, id, sizeof(running.id)))
        return 0;
    refresh_running();
    if (running.state == P4FD_VALID)
        return 1;
    if (running.state != P4FD_PENDING || !krnP4ABConfirm())
        return 0;
    refresh_running();
    return running.state == P4FD_VALID;
}

#endif
