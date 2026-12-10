/*
    Copyright (c) 2026, The AROS Development Team. All rights reserved.

    Desc: Optional native image boot nodes for configured flash units.
*/

#include <aros/debug.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <dos/filehandler.h>
#include <libraries/expansion.h>

#include "../flash/flash_resource.h"
struct FlashDiskBase;
#include LC_LIBDEFS_FILE

static void FlashDiskAddBootNode(ULONG unitnum, const struct P4FlashDiskExtent *extent)
{
    TEXT fd_UnitName[5] = { 'f', 'd', 0, 0, 0 };
    ULONG sectors = extent->size / P4_FLASHDISK_BLOCK_SIZE;

    if (unitnum >= 10)
    {
        fd_UnitName[2] = '0' + unitnum / 10;
        fd_UnitName[3] = '0' + unitnum % 10;
    }
    else
        fd_UnitName[2] = '0' + unitnum;

    IPTR pp[4 + DE_BOOTBLOCKS + 1] = { 0 };
    struct DeviceNode *devnode;

    if ((ExpansionBase = TaggedOpenLibrary(TAGGEDOPEN_EXPANSION)) == NULL)
    {
        bug("[FlashDisk] expansion.library did not open; no boot node\n");
        return;
    }

    pp[0]                       = (IPTR)fd_UnitName;
    pp[1]                       = (IPTR)MOD_NAME_STRING;
    pp[2]                       = unitnum;
    pp[3]                       = 0;                    /* flags */

    /*
     * One sector per cylinder, which is flat LBA.  The geometry this device
     * reports has no heads or tracks to speak of, and pretending otherwise
     * would only give initPartitionHandle() a boundary to trip over.
     */
    pp[DE_TABLESIZE    + 4]     = DE_BOOTBLOCKS;
    pp[DE_SIZEBLOCK    + 4]     = P4_FLASHDISK_BLOCK_SIZE / 4;
    pp[DE_NUMHEADS     + 4]     = 1;
    pp[DE_SECSPERBLOCK + 4]     = 1;
    pp[DE_BLKSPERTRACK + 4]     = 1;
    pp[DE_RESERVEDBLKS + 4]     = 2;
    pp[DE_LOWCYL       + 4]     = 0;
    pp[DE_HIGHCYL      + 4]     = sectors - 1;
    pp[DE_NUMBUFFERS   + 4]     = 10;

    /*
     * These three are inherited by every non-RDB partition found below this
     * node, in AddPartitionVolume(), because an MBR carries no equivalent.
     * MEMF_PUBLIC without MEMF_31BIT: reads land wherever the caller asked,
     * PSRAM at 0x48000000 included, because CopyMem() out of the mapped
     * window has no addressing limit of its own.
     */
    pp[DE_BUFMEMTYPE   + 4]     = MEMF_PUBLIC;
    pp[DE_MAXTRANSFER  + 4]     = 0x00200000;
    pp[DE_MASK         + 4]     = 0x7FFFFFFE;

    pp[DE_BOOTPRI      + 4]     = extent->bootpri;
    pp[DE_DOSTYPE      + 4]     = 0;
    pp[DE_CONTROL      + 4]     = 0;
    pp[DE_BOOTBLOCKS   + 4]     = 2;

    devnode = MakeDosNode(pp);
    if (devnode == NULL)
    {
        bug("[FlashDisk] MakeDosNode() failed; no boot node\n");
        return;
    }

    if (AddBootNode(extent->bootpri, 0, devnode, NULL))
        bug("[FlashDisk] boot node %s at priority %ld, %lu sectors\n",
            fd_UnitName, (long)extent->bootpri,
            (unsigned long)sectors);
    else
        bug("[FlashDisk] AddBootNode() refused %s\n", fd_UnitName);
}
static int FlashDiskRegisterBootNodes(LIBBASETYPEPTR LIBBASE)
{
    ULONG i;

    struct FlashResource *flash = OpenResource("flash.resource");
    if (!flash)
        return FALSE;

    for (i = 0; i < P4_FLASHDISK_MAX_UNITS; i++)
    {
        const struct P4FlashDiskExtent *extent = flash->unit(i);

        if (extent && extent->bootpri >= -128 && extent->bootpri <= 127)
            FlashDiskAddBootNode(i, extent);
    }
    return TRUE;
}

ADD2INITLIB(FlashDiskRegisterBootNodes, 1)
