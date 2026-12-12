/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Synchronous block access to configured flash partitions.
*/

#define DEBUG 0
#include <aros/debug.h>

#include <proto/exec.h>

#include <string.h>

#include <exec/types.h>
#include <exec/exec.h>
#include <exec/io.h>
#include <exec/errors.h>
#include <devices/trackdisk.h>
#include <devices/newstyle.h>

#include "../flash/flash_resource.h"

struct FlashDiskBase;
#include LC_LIBDEFS_FILE

#define FLASHDISK_SECTOR_SIZE   P4_FLASHDISK_BLOCK_SIZE

/*
   Mapping costs a cache invalidate over the pages it covers, so a request is
   served in bounded pieces rather than mapped whole.  64 KB is one MMU page
   on this SoC, and no caller asks for more anyway: partition.library reads a
   sector at a time and FAT's cache reads thirty-two.
*/
#define FLASHDISK_CHUNK         0x10000UL

struct FlashDiskUnit
{
    struct Unit unit;
    const struct P4FlashDiskExtent *extent;
};

static struct FlashDiskUnit FlashDiskUnits[P4_FLASHDISK_MAX_UNITS];
static struct FlashResource *Flash;

static ULONG FlashDiskSectors(const struct FlashDiskUnit *unit)
{
    return unit->extent->size / FLASHDISK_SECTOR_SIZE;
}

static int FlashDiskCheck(struct IOStdReq *io, UQUAD offset, ULONG size)
{
    io->io_Actual = 0;
    if ((offset | io->io_Length) % FLASHDISK_SECTOR_SIZE)
        io->io_Error = IOERR_BADLENGTH;
    else if (offset > size || io->io_Length > size - offset ||
             (io->io_Length && !io->io_Data))
        io->io_Error = IOERR_BADADDRESS;
    return !io->io_Error;
}

static void FlashDiskRead(const struct FlashDiskUnit *unit, struct IOStdReq *io)
{
    UBYTE *dest = io->io_Data;
    ULONG length = io->io_Length;
    UQUAD offset = ((UQUAD)io->io_Actual << 32) | io->io_Offset;

    if (!FlashDiskCheck(io, offset, unit->extent->size))
        return;

    while (length)
    {
        ULONG piece = length > FLASHDISK_CHUNK ? FLASHDISK_CHUNK : length;

        if (!Flash->read(Flash, unit - FlashDiskUnits, (ULONG)offset, dest, piece))
        {
            io->io_Error = TDERR_NotSpecified;
            return;
        }
        dest += piece;
        offset += piece;
        length -= piece;
        io->io_Actual += piece;
    }
}

static void FlashDiskWrite(const struct FlashDiskUnit *unit, struct IOStdReq *io)
{
    const UBYTE *src = io->io_Data;
    ULONG length = io->io_Length;
    UQUAD offset = ((UQUAD)io->io_Actual << 32) | io->io_Offset;

    if (!unit->extent->writable)
    {
        io->io_Actual = 0;
        io->io_Error = TDERR_WriteProt;
        return;
    }
    if (!FlashDiskCheck(io, offset, unit->extent->size) || !length)
        return;

    if (!Flash->write(Flash, unit - FlashDiskUnits, (ULONG)offset, src,
                      length, &io->io_Actual))
        io->io_Error = TDERR_NotSpecified;
}

static void FlashDiskGeometry(struct FlashDiskUnit *unit, struct IOStdReq *io)
{
    struct DriveGeometry *dg = io->io_Data;

    io->io_Actual = 0;
    if (!dg)
    {
        io->io_Error = IOERR_BADADDRESS;
        return;
    }
    if (io->io_Length < sizeof(struct DriveGeometry))
    {
        io->io_Error = IOERR_BADLENGTH;
        return;
    }

    memset(dg, 0, sizeof(struct DriveGeometry));
    dg->dg_SectorSize   = FLASHDISK_SECTOR_SIZE;
    dg->dg_TotalSectors = FlashDiskSectors(unit);
    dg->dg_Cylinders    = FlashDiskSectors(unit);
    dg->dg_CylSectors   = 1;
    dg->dg_Heads        = 1;
    dg->dg_TrackSectors = 1;
    dg->dg_BufMemType   = MEMF_PUBLIC;
    dg->dg_DeviceType   = DG_DIRECT_ACCESS;
    /* Not removable: it is soldered to the board. */
    dg->dg_Flags        = 0;

    io->io_Actual = sizeof(struct DriveGeometry);
    io->io_Error  = 0;
}

static const UWORD FlashDiskSupported[] =
{
    NSCMD_DEVICEQUERY,
    CMD_RESET, CMD_READ, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
    TD_MOTOR, TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS,
    TD_GETGEOMETRY, TD_READ64, NSCMD_TD_READ64,
    CMD_WRITE, TD_WRITE64, NSCMD_TD_WRITE64,
    TD_FORMAT, TD_FORMAT64, NSCMD_TD_FORMAT64,
    0
};

static void FlashDiskQuery(struct IOStdReq *io)
{
    struct NSDeviceQueryResult *d = io->io_Data;

    io->io_Actual = 0;
    if (!d)
    {
        io->io_Error = IOERR_BADADDRESS;
        return;
    }
    if (io->io_Length < sizeof(struct NSDeviceQueryResult))
    {
        io->io_Error = IOERR_BADLENGTH;
        return;
    }

    d->DevQueryFormat    = 0;
    d->SizeAvailable     = sizeof(struct NSDeviceQueryResult);
    d->DeviceType        = NSDEVTYPE_TRACKDISK;
    d->DeviceSubType     = 0;
    d->SupportedCommands = (UWORD *)FlashDiskSupported;

    io->io_Actual = sizeof(struct NSDeviceQueryResult);
    io->io_Error  = 0;
}

AROS_LH1(void, BeginIO,
    AROS_LHA(struct IORequest *, io, A1),
    LIBBASETYPEPTR, LIBBASE, 5, FlashDisk)
{
    AROS_LIBFUNC_INIT

    struct FlashDiskUnit *unit = (struct FlashDiskUnit *)io->io_Unit;
    struct IOStdReq *std = (struct IOStdReq *)io;

    io->io_Error = 0;

    if (!unit || !unit->extent)
    {
        std->io_Actual = 0;
        io->io_Error = IOERR_OPENFAIL;
        goto done;
    }

    switch (io->io_Command)
    {
    case CMD_READ:
        std->io_Actual = 0;
        /* fall through */
    case TD_READ64:
    case NSCMD_TD_READ64:
        FlashDiskRead(unit, std);
        break;

    case TD_GETGEOMETRY:
        FlashDiskGeometry(unit, std);
        break;

    case NSCMD_DEVICEQUERY:
        FlashDiskQuery(std);
        break;

    case TD_PROTSTATUS:
        std->io_Actual = unit->extent->writable ? 0 : (ULONG)-1;
        break;

    case TD_CHANGENUM:
        /* Soldered down, so the medium has never changed. */
        std->io_Actual = 1;
        break;

    case TD_CHANGESTATE:
        /* Zero means a medium is present, and one always is. */
        std->io_Actual = 0;
        break;

    case CMD_RESET:
    case CMD_UPDATE:
    case CMD_CLEAR:
    case CMD_FLUSH:
    case TD_MOTOR:
        std->io_Actual = 0;
        break;

    case CMD_WRITE:
    case TD_FORMAT:
        std->io_Actual = 0;
        /* fall through */
    case TD_WRITE64:
    case NSCMD_TD_WRITE64:
    case TD_FORMAT64:
    case NSCMD_TD_FORMAT64:
        FlashDiskWrite(unit, std);
        break;

    /* Everything else is simply not implemented. */
    default:
        std->io_Actual = 0;
        io->io_Error = IOERR_NOCMD;
        break;
    }

done:
    if (!(io->io_Flags & IOF_QUICK))
        ReplyMsg(&io->io_Message);

    AROS_LIBFUNC_EXIT
}

AROS_LH1(LONG, AbortIO,
    AROS_LHA(struct IORequest *, io, A1),
    LIBBASETYPEPTR, LIBBASE, 6, FlashDisk)
{
    AROS_LIBFUNC_INIT

    /* Every request completes inside BeginIO, so there is never one to
       abort. */
    return 0;

    AROS_LIBFUNC_EXIT
}

static int FlashDiskInit(LIBBASETYPEPTR LIBBASE)
{
    ULONG i;

    Flash = OpenResource("flash.resource");
    if (!Flash)
        return FALSE;
    for (i = 0; i < P4_FLASHDISK_MAX_UNITS; i++)
    {
        struct FlashDiskUnit *unit = &FlashDiskUnits[i];

        NEWLIST(&unit->unit.unit_MsgPort.mp_MsgList);
        unit->unit.unit_MsgPort.mp_Node.ln_Type = NT_MSGPORT;
        unit->unit.unit_MsgPort.mp_Flags = PA_IGNORE;
        unit->extent = Flash->unit(i);
    }
    return TRUE;
}

static int FlashDiskOpen(LIBBASETYPEPTR LIBBASE, struct IORequest *iorq,
                         ULONG unitnum, ULONG flags)
{
    if (unitnum >= P4_FLASHDISK_MAX_UNITS || !FlashDiskUnits[unitnum].extent)
    {
        iorq->io_Error = IOERR_OPENFAIL;
        return FALSE;
    }

    iorq->io_Unit = (struct Unit *)&FlashDiskUnits[unitnum];
    iorq->io_Error = 0;
    return TRUE;
}

static int FlashDiskClose(LIBBASETYPEPTR LIBBASE, struct IORequest *iorq)
{
    iorq->io_Unit = NULL;
    return TRUE;
}

ADD2INITLIB(FlashDiskInit, 0)
ADD2OPENDEV(FlashDiskOpen, 0)
ADD2CLOSEDEV(FlashDiskClose, 0)
