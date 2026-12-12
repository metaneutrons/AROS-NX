/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Validate and submit combined ESP32-P4 app updates.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dos/dos.h>
#include <exec/io.h>
#include <exec/resident.h>
#include <defines/flash.h>
#include <proto/exec.h>
#include <mbedtls/sha256.h>

#include "flashdeploy_protocol.h"

static ULONG read_le32(const UBYTE *p)
{
    return (ULONG)p[0] | (ULONG)p[1] << 8 | (ULONG)p[2] << 16 | (ULONG)p[3] << 24;
}

static UBYTE *read_image(const char *path, ULONG limit, ULONG *size)
{
    FILE *file;
    long length;
    UBYTE *bytes = NULL;

    if (strncmp(path, "RAM:", 4) != 0 || !(file = fopen(path, "rb")))
        return NULL;
    if (!fseek(file, 0, SEEK_END) && (length = ftell(file)) > 0 &&
        (ULONG)length <= limit && !fseek(file, 0, SEEK_SET))
    {
        bytes = malloc(length);
        if (bytes && (fread(bytes, 1, length, file) != (size_t)length ||
                      fgetc(file) != EOF || ferror(file)))
        {
            free(bytes);
            bytes = NULL;
        }
        if (bytes)
            *size = length;
    }
    fclose(file);
    return bytes;
}

static int hash_matches(const UBYTE *bytes, ULONG size, const UBYTE *expected)
{
    UBYTE actual[P4FD_ID_BYTES];

    return mbedtls_sha256(bytes, size, actual, 0) == 0 &&
           memcmp(actual, expected, sizeof(actual)) == 0;
}

static int valid_app_image(const UBYTE *app, ULONG bytes)
{
    ULONG cursor = P4FD_ESP_IMAGE_HEADER_BYTES;
    ULONG image_end;
    UBYTE checksum = 0xef;
    unsigned segment;

    if (!app || bytes < P4FD_ESP_IMAGE_HEADER_BYTES + P4FD_ESP_IMAGE_SEGMENT_HEADER_BYTES + 1 + P4FD_ID_BYTES ||
        bytes > P4FD_APP_LIMIT || app[0] != 0xe9 || !app[1] ||
        app[1] > P4FD_ESP_IMAGE_MAX_SEGMENTS || app[12] != P4FD_ESP_CHIP_ID ||
        app[13] != 0 || app[23] != 1)
        return 0;

    for (segment = 0; segment < app[1]; ++segment)
    {
        ULONG length, j;

        if (cursor > bytes || bytes - cursor < P4FD_ESP_IMAGE_SEGMENT_HEADER_BYTES)
            return 0;
        length = read_le32(app + cursor + 4);
        if (!length || length > bytes - cursor - P4FD_ESP_IMAGE_SEGMENT_HEADER_BYTES)
            return 0;
        cursor += P4FD_ESP_IMAGE_SEGMENT_HEADER_BYTES;
        for (j = 0; j < length; ++j)
            checksum ^= app[cursor + j];
        cursor += length;
    }

    if (cursor > ~0UL - 16)
        return 0;
    image_end = (cursor + 1 + 15) & ~15UL;
    return image_end <= bytes && image_end && app[image_end - 1] == checksum &&
           bytes - image_end == P4FD_ID_BYTES &&
           hash_matches(app, image_end, app + image_end);
}

static int decode_id(const char *text, UBYTE *id)
{
    static const char digits[] = "0123456789abcdef";
    unsigned i;

    if (strlen(text) != 2 * P4FD_ID_BYTES)
        return 0;
    for (i = 0; i < P4FD_ID_BYTES; ++i)
    {
        const char *hi = strchr(digits, text[2 * i]);
        const char *lo = strchr(digits, text[2 * i + 1]);
        if (!hi || !lo)
            return 0;
        id[i] = (hi - digits) * 16 + (lo - digits);
    }
    return 1;
}

static int request(APTR FlashBase, struct IOStdReq *io, UWORD command, void *data, ULONG bytes)
{
    if (FlashBase)
    {
        switch (command)
        {
        case P4FD_STATUS:  return FlashGetBootStatus(data, bytes);
        case P4FD_INSTALL: return FlashInstallPair(data, bytes);
        case P4FD_CONFIRM: return FlashConfirmBoot(data, bytes);
        default:           return FALSE;
        }
    }
    io->io_Command = command;
    io->io_Data = data;
    io->io_Length = bytes;
    return DoIO((struct IORequest *)io) == 0 && io->io_Actual == bytes;
}

int main(int argc, char **argv)
{
    struct MsgPort *port = NULL;
    struct IOStdReq *io = NULL;
    const struct Resident *resident;
    APTR flash = NULL;
    int opened = 0;
    struct P4FlashDeployStatus status;
    UBYTE id[P4FD_ID_BYTES];
    int result = RETURN_FAIL;
    int install = argc == 3 && !strcmp(argv[1], "INSTALL");
    int inspect = argc == 2 && !strcmp(argv[1], "STATUS");
    int confirm = argc == 3 && !strcmp(argv[1], "CONFIRM") && decode_id(argv[2], id);

    if (!install && !inspect && !confirm)
    {
        fprintf(stderr, "Usage: FlashDeploy STATUS | INSTALL RAM:app | CONFIRM id\n");
        return result;
    }
    resident = FindResident("flash.resource");
    if (resident && resident->rt_Type == NT_RESOURCE && resident->rt_Version >= FLASH_BOOT_API_VERSION)
        flash = OpenResource("flash.resource");
    else
    {
        /* Earlier cores exposed these commands through a device. */
        port = CreateMsgPort();
        io = port ? (struct IOStdReq *)CreateIORequest(port, sizeof(*io)) : NULL;
        opened = io && (!OpenDevice("p4bootctrl.device", 0, (struct IORequest *)io, 0) ||
                        !OpenDevice("flashdisk.device", 0, (struct IORequest *)io, 0));
    }
    if (flash || opened)
    {
        if (!request(flash, io, P4FD_STATUS, &status, sizeof(status)))
            fprintf(stderr, "Paired A/B flashing is unavailable on this system\n");
        else if (install)
        {
            struct P4FlashDeployImage image = {0};

            image.core = read_image(argv[2], P4FD_APP_LIMIT, &image.core_bytes);
            image.bsp = NULL;
            image.bsp_bytes = 0;
            if (!image.core || !valid_app_image(image.core, image.core_bytes))
                fprintf(stderr, "Invalid ESP32-P4 app image, checksum or SHA-256 digest\n");
            else if (!request(flash, io, P4FD_INSTALL, &image, sizeof(image)))
                fprintf(stderr, "Inactive slot write or verification failed\n");
            else
            {
                puts("FLASHDEPLOY INSTALLED");
                result = RETURN_OK;
            }
            free((void *)image.core);
        }
        else if (confirm && !request(flash, io, P4FD_CONFIRM, id, sizeof(id)))
            fprintf(stderr, "Booted image ID or trial state does not match\n");
        else if (request(flash, io, P4FD_STATUS, &status, sizeof(status)))
        {
            printf("FLASHDEPLOY STATUS %lu %lu ", (unsigned long)status.slot, (unsigned long)status.state);
            for (unsigned i = 0; i < sizeof(status.id); ++i)
                printf("%02x", (unsigned)status.id[i]);
            putchar('\n');
            result = RETURN_OK;
        }
        if (opened)
            CloseDevice((struct IORequest *)io);
    }
    else
        fprintf(stderr, "A/B boot control is unavailable\n");
    if (io)
        DeleteIORequest(io);
    if (port)
        DeleteMsgPort(port);
    return result;
}
