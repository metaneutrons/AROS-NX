/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */

#include <aros/macros.h>
#include <devices/trackdisk.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <proto/dos.h>
#include <proto/exec.h>

#include <stdio.h>
#include <string.h>
#include <zlib.h>

#define DEVICE "sdcard.device"
#define VOLUME_NAME "SDCARD0P0"
#define VOLUME VOLUME_NAME ":"
#define LOCK_DIR "RAM:SDdeploy.lock"
#define PENDING "RAM:SDdeploy.pending"
#define SECTOR 512
#define CHUNK (64 * SECTOR)

struct layout
{
    ULONG start, count;
};

static ULONG le32(const UBYTE *p)
{
    return (ULONG)p[0] | (ULONG)p[1] << 8 |
           (ULONG)p[2] << 16 | (ULONG)p[3] << 24;
}

static BOOL partition(const UBYTE *mbr, struct layout *part)
{
    const UBYTE *entry = mbr + 446;
    if (mbr[510] != 0x55 || mbr[511] != 0xaa ||
        (entry[4] != 0x0b && entry[4] != 0x0c) ||
        (entry[0] != 0 && entry[0] != 0x80))
        return FALSE;
    for (unsigned i = 16; i < 64; ++i)
        if (entry[i])
            return FALSE;
    part->start = le32(entry + 8);
    part->count = le32(entry + 12);
    /* This utility uses the 32-bit byte offset of IOStdReq. */
    return part->start && part->count && part->start <= 0x7fffff &&
           part->count <= 0x800000 - part->start;
}

static BOOL disk_io(struct IOStdReq *io, UWORD cmd, ULONG lba,
                    APTR buffer, ULONG length)
{
    io->io_Command = cmd;
    io->io_Offset = lba * SECTOR;
    io->io_Length = length;
    io->io_Data = buffer;
    io->io_Actual = 0;
    if (DoIO((struct IORequest *)io) || io->io_Actual != length)
    {
        fprintf(stderr, "SD I/O command %u at LBA %lu: error %d, %lu/%lu bytes\n",
                cmd, (unsigned long)lba, io->io_Error,
                (unsigned long)io->io_Actual, (unsigned long)length);
        return FALSE;
    }
    return TRUE;
}

static BOOL fat32_boot(const UBYTE *b, const struct layout *part)
{
    return b[510] == 0x55 && b[511] == 0xaa &&
           b[11] == 0 && b[12] == 2 && b[13] != 0 &&
           b[17] == 0 && b[18] == 0 && b[22] == 0 && b[23] == 0 &&
           le32(b + 28) == part->start && le32(b + 32) == part->count &&
           le32(b + 36) != 0;
}

static BOOL image_read(gzFile image, UBYTE *buffer, ULONG length)
{
    if (gzread(image, buffer, length) == (int)length)
        return TRUE;
    int error;
    fprintf(stderr, "Unexpected end or invalid gzip: %s\n", gzerror(image, &error));
    return FALSE;
}

static BOOL update_chunk(struct IOStdReq *io, ULONG lba, const UBYTE *image,
                         UBYTE *card, ULONG sectors, ULONG *written)
{
    if (!disk_io(io, CMD_READ, lba, card, sectors * SECTOR))
        return FALSE;
    for (ULONG first = 0; first < sectors;)
    {
        if (!memcmp(image + first * SECTOR, card + first * SECTOR, SECTOR))
        {
            ++first;
            continue;
        }
        ULONG end = first + 1;
        while (end < sectors &&
               memcmp(image + end * SECTOR, card + end * SECTOR, SECTOR))
            ++end;
        ULONG length = (end - first) * SECTOR;
        const UBYTE *expected = image + first * SECTOR;
        UBYTE *actual = card + first * SECTOR;
        if (!disk_io(io, CMD_WRITE, lba + first, (APTR)expected, length) ||
            !disk_io(io, CMD_READ, lba + first, actual, length))
            return FALSE;
        if (memcmp(expected, actual, length))
        {
            fprintf(stderr, "SD readback mismatch at LBA %lu\n",
                    (unsigned long)(lba + first));
            return FALSE;
        }
        *written += end - first;
        first = end;
    }
    return TRUE;
}

static BOOL process_image(gzFile image, const struct layout *part, UBYTE *data,
                          UBYTE *card, struct IOStdReq *io, ULONG *written)
{
    if (gzrewind(image) || gzdirect(image))
        return FALSE;
    /* Skip the image MBR and the pre-partition gap. Neither is written. */
    for (ULONG left = part->start; left;)
    {
        ULONG count = left < CHUNK / SECTOR ? left : CHUNK / SECTOR;
        if (!image_read(image, data, count * SECTOR))
            return FALSE;
        left -= count;
    }
    for (ULONG offset = 0; offset < part->count;)
    {
        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C)
        {
            fprintf(stderr, "SD deployment interrupted\n");
            return FALSE;
        }
        ULONG count = part->count - offset;
        if (count > CHUNK / SECTOR)
            count = CHUNK / SECTOR;
        if (!image_read(image, data, count * SECTOR))
            return FALSE;
        if (!offset && !fat32_boot(data, part))
        {
            fprintf(stderr, "Image does not contain the expected FAT32 partition\n");
            return FALSE;
        }
        if (io && !update_chunk(io, part->start + offset, data, card, count, written))
            return FALSE;
        offset += count;
        if (io && (!(offset % 8192) || offset == part->count))
        {
            printf("Verified %lu/%lu sectors, wrote %lu\n",
                   (unsigned long)offset, (unsigned long)part->count,
                   (unsigned long)*written);
            fflush(stdout);
        }
    }
    int error;
    int extra = gzread(image, data, 1);
    gzerror(image, &error);
    if (extra != 0 || !gzeof(image) || (error != Z_OK && error != Z_STREAM_END))
    {
        fprintf(stderr, "Wrong image length or invalid gzip trailer\n");
        return FALSE;
    }
    return TRUE;
}

static BOOL volume_matches(void)
{
    struct DosList *list = LockDosList(LDF_DEVICES | LDF_READ);
    BOOL matches = FALSE;
    if (list)
    {
        struct DosList *node = FindDosEntry(list, VOLUME_NAME, LDF_DEVICES);
        if (node && node->dol_misc.dol_handler.dol_Startup)
        {
            const struct FileSysStartupMsg *startup =
                BADDR(node->dol_misc.dol_handler.dol_Startup);
            BSTR device = startup->fssm_Device;
            matches = startup->fssm_Unit == 0 && device &&
                      AROS_BSTR_strlen(device) == sizeof(DEVICE) - 1 &&
                      !memcmp(AROS_BSTR_ADDR(device), DEVICE, sizeof(DEVICE) - 1);
        }
        UnLockDosList(LDF_DEVICES | LDF_READ);
    }
    return matches;
}

static BOOL prepare_volume(void)
{
    struct MsgPort *handler = DeviceProc(VOLUME);
    BPTR pending = Lock(PENDING, ACCESS_READ);
    if (pending)
        UnLock(pending);
    else
    {
        BPTR sys = Lock("SYS:", ACCESS_READ);
        BPTR sd = Lock(VOLUME, ACCESS_READ);
        BOOL safe = sys && sd && SameLock(sys, sd) == LOCK_DIFFERENT;
        if (sd)
            UnLock(sd);
        if (sys)
            UnLock(sys);
        if (!safe || !handler || !DoPkt(handler, ACTION_FLUSH, 0, 0, 0, 0, 0))
        {
            fprintf(stderr, "Cannot verify and flush %s with SYS: on another disk\n", VOLUME);
            return FALSE;
        }
    }
    if (!handler || !Inhibit(VOLUME, DOSTRUE))
    {
        fprintf(stderr, "Cannot inhibit %s\n", VOLUME);
        return FALSE;
    }
    if (!pending)
    {
        BPTR marker = Open(PENDING, MODE_NEWFILE);
        if (!marker)
        {
            Inhibit(VOLUME, DOSFALSE);
            fprintf(stderr, "Cannot record pending update in RAM:\n");
            return FALSE;
        }
        Close(marker);
    }
    return TRUE;
}

int main(int argc, char **argv)
{
    int rc = RETURN_FAIL;
    struct MsgPort *port = NULL;
    struct IOStdReq *io = NULL;
    struct layout image_part, card_part;
    struct DriveGeometry geometry;
    BOOL opened = FALSE;
    BPTR guard = 0;
    gzFile image = NULL;
    ULONG written = 0;
    UBYTE *data = NULL, *card = NULL;
    if (argc != 3 || (strcmp(argv[2], "CHECK") && strcmp(argv[2], "APPLY")) ||
        strncmp(argv[1], "RAM:", 4))
    {
        fprintf(stderr, "Usage: SDdeploy RAM:image.img.gz CHECK|APPLY\n");
        return rc;
    }
    BOOL apply = !strcmp(argv[2], "APPLY");
    /* Don't prompt on the console if a disk or volume cannot be opened. */
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
    guard = CreateDir(LOCK_DIR);
    if (!guard)
    {
        fprintf(stderr, "Cannot take SD deployment lock at %s\n", LOCK_DIR);
        goto out;
    }
    image = gzopen(argv[1], "rb");
    port = CreateMsgPort();
    if (port)
        io = (struct IOStdReq *)CreateIORequest(port, sizeof(*io));
    data = AllocVec(CHUNK, MEMF_PUBLIC);
    card = AllocVec(CHUNK, MEMF_PUBLIC);
    if (!image || !io || !data || !card ||
        OpenDevice(DEVICE, 0, (struct IORequest *)io, 0))
    {
        fprintf(stderr, "Cannot open the staged image or " DEVICE " unit 0\n");
        goto out;
    }
    opened = TRUE;
    if (!volume_matches())
    {
        fprintf(stderr, "%s does not belong to " DEVICE " unit 0\n", VOLUME);
        goto out;
    }
    if (!disk_io(io, TD_GETGEOMETRY, 0, &geometry, sizeof(geometry)) ||
        geometry.dg_SectorSize != SECTOR ||
        !disk_io(io, CMD_READ, 0, card, SECTOR) ||
        !partition(card, &card_part) ||
        card_part.start + card_part.count > geometry.dg_TotalSectors ||
        gzdirect(image) || !image_read(image, data, SECTOR) ||
        !partition(data, &image_part) ||
        image_part.start != card_part.start || image_part.count != card_part.count)
    {
        fprintf(stderr, "Card and image must have one matching FAT32 MBR partition\n");
        goto out;
    }
    if (!process_image(image, &image_part, data, card, NULL, &written))
        goto out;
    if (apply)
    {
        io->io_Command = TD_PROTSTATUS;
        io->io_Actual = 0;
        if (DoIO((struct IORequest *)io) || io->io_Actual)
        {
            fprintf(stderr, "SD card is write-protected\n");
            goto out;
        }
        if (!prepare_volume())
            goto out;
        if (!process_image(image, &image_part, data, card, io, &written))
        {
            fprintf(stderr, "SD stays inhibited. Retry with a valid image before rebooting.\n");
            goto out;
        }
    }
    printf("SDDEPLOY %s start=%lu sectors=%lu written=%lu\n",
           apply ? "APPLIED" : "CHECKED", (unsigned long)card_part.start,
           (unsigned long)card_part.count, (unsigned long)written);
    rc = RETURN_OK;
out:
    if (opened)
        CloseDevice((struct IORequest *)io);
    if (io)
        DeleteIORequest(io);
    if (port)
        DeleteMsgPort(port);
    if (image)
        gzclose(image);
    if (data)
        FreeVec(data);
    if (card)
        FreeVec(card);
    if (guard)
    {
        UnLock(guard);
        DeleteFile(LOCK_DIR);
    }
    return rc;
}
