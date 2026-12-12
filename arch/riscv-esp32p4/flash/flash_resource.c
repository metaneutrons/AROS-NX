/* Runtime coordination for the P4 NOR controller. */
#include <proto/exec.h>
#include "../../../rom/flash/nor_write.h"
#include "kernel_intern.h"
#include "flash_resource.h"
#include LC_LIBDEFS_FILE

struct FlashNvsSession
{
    struct Node node;
    struct P4FlashDiskExtent region;
};

static int contains(const struct P4FlashDiskExtent *extent, ULONG offset, ULONG length)
{
    return extent && offset <= extent->size && length <= extent->size - offset;
}

static int readUnit(struct FlashResource *flash, ULONG unit, ULONG offset,
                    void *dest, ULONG length)
{
    const struct P4FlashDiskExtent *extent = flash->unit(unit);
    int ok;

    if (!contains(extent, offset, length) || (length && !dest))
        return 0;
    if (!length)
        return 1;
    ObtainSemaphore(&flash->lock);
    ok = krnP4FlashCopy(extent->base + offset, dest, length);
    ReleaseSemaphore(&flash->lock);
    return ok;
}

struct SectorContext
{
    ULONG unit, base;
};

static int readSector(void *opaque, uint64_t offset, void *sector)
{
    const struct SectorContext *ctx = opaque;
    return krnP4FlashCopy(ctx->base + (ULONG)offset, sector, P4_FLASHDISK_ERASE_SIZE);
}

static int replaceSector(void *opaque, uint64_t offset, const void *sector)
{
    const struct SectorContext *ctx = opaque;
    return krnP4FlashDiskWriteSector(ctx->unit, (ULONG)offset, sector);
}

static int writeUnit(struct FlashResource *flash, ULONG unit, ULONG offset,
                     const void *data, ULONG length, ULONG *completed)
{
    const struct P4FlashDiskExtent *extent = flash->unit(unit);
    size_t actual;
    int ok;

    *completed = 0;
    if (!contains(extent, offset, length) || !extent->writable)
        return 0;
    struct SectorContext ctx = {unit, extent->base};
    struct NorRegion region = {&ctx, extent->size, P4_FLASHDISK_ERASE_SIZE,
                               readSector, replaceSector};
    ObtainSemaphore(&flash->lock);
    ok = nor_write(&region, offset, data, length, flash->scratch, &actual);
    ReleaseSemaphore(&flash->lock);
    *completed = actual;
    return ok;
}

#ifdef P4_FLASH_LAYOUT_AB
/* Update policy supplies a whole sector. The low-level writer checks its
 * OTA extent and verifies the programmed bytes before releasing the chip. */
static int storeUpdateSector(void *context, ULONG pos, const void *data)
{
    struct FlashResource *flash = context;
    int ok;

    ObtainSemaphore(&flash->lock);
    ok = krnP4FlashCopy(pos, flash->scratch, P4_FLASHDISK_ERASE_SIZE) &&
         (!memcmp(data, flash->scratch, P4_FLASHDISK_ERASE_SIZE) ||
          krnP4FlashUpdateSector(pos, data));
    ReleaseSemaphore(&flash->lock);
    return ok;
}

#endif

static int flashInit(LIBBASETYPEPTR LIBBASE)
{
    InitSemaphore(&LIBBASE->lock);
    InitSemaphore(&LIBBASE->nvsLock);
    NEWLIST(&LIBBASE->nvsSessions);
    LIBBASE->unit = krnP4FlashDiskUnit;
    LIBBASE->read = readUnit;
    LIBBASE->write = writeUnit;
#ifdef P4_FLASH_LAYOUT_AB
    InitSemaphore(&LIBBASE->updateLock);
#endif
    return TRUE;
}

ADD2INITLIB(flashInit, 0)

static struct FlashNvsSession *findNvsSession(struct FlashResource *flash,
                                              APTR handle)
{
    struct Node *node = flash->nvsSessions.lh_Head;

    while (node->ln_Succ)
    {
        if ((APTR)node == handle)
            return (struct FlashNvsSession *)node;
        node = node->ln_Succ;
    }
    return NULL;
}

static int nvsRegionActive(struct FlashResource *flash,
                           const struct P4FlashDiskExtent *region)
{
    struct Node *node = flash->nvsSessions.lh_Head;

    while (node->ln_Succ)
    {
        const struct FlashNvsSession *session =
            (const struct FlashNvsSession *)node;
        if (session->region.base == region->base &&
            session->region.size == region->size)
            return 1;
        node = node->ln_Succ;
    }
    return 0;
}

AROS_LH2(LONG, FlashGetBootStatus,
    AROS_LHA(struct P4FlashDeployStatus *, status, A0),
    AROS_LHA(ULONG, bytes, D0),
    LIBBASETYPEPTR, LIBBASE, 1, Flash)
{
    AROS_LIBFUNC_INIT
#ifdef P4_FLASH_LAYOUT_AB
    LONG ok;
    if (!status || bytes != sizeof(struct P4FlashDeployStatus))
        return FALSE;
    ObtainSemaphore(&LIBBASE->updateLock);
    ok = krnP4OtaStatus(status);
    ReleaseSemaphore(&LIBBASE->updateLock);
    return ok;
#else
    return FALSE;
#endif
    AROS_LIBFUNC_EXIT
}

AROS_LH2(LONG, FlashInstallPair,
    AROS_LHA(const struct P4FlashDeployImage *, image, A0),
    AROS_LHA(ULONG, bytes, D0),
    LIBBASETYPEPTR, LIBBASE, 2, Flash)
{
    AROS_LIBFUNC_INIT
#ifdef P4_FLASH_LAYOUT_AB
    const struct P4UpdateWriter writer = {LIBBASE, storeUpdateSector};
    LONG ok;
    if (!image || bytes != sizeof(struct P4FlashDeployImage))
        return FALSE;
    ObtainSemaphore(&LIBBASE->updateLock);
    ok = krnP4OtaInstall(image, &writer);
    ReleaseSemaphore(&LIBBASE->updateLock);
    return ok;
#else
    return FALSE;
#endif
    AROS_LIBFUNC_EXIT
}

AROS_LH2(LONG, FlashConfirmBoot,
    AROS_LHA(const UBYTE *, id, A0),
    AROS_LHA(ULONG, bytes, D0),
    LIBBASETYPEPTR, LIBBASE, 3, Flash)
{
    AROS_LIBFUNC_INIT
#ifdef P4_FLASH_LAYOUT_AB
    const struct P4UpdateWriter writer = {LIBBASE, storeUpdateSector};
    LONG ok;
    if (!id || bytes != P4FD_ID_BYTES)
        return FALSE;
    ObtainSemaphore(&LIBBASE->updateLock);
    ok = krnP4OtaConfirm(id, &writer);
    ReleaseSemaphore(&LIBBASE->updateLock);
    return ok;
#else
    return FALSE;
#endif
    AROS_LIBFUNC_EXIT
}

AROS_LH3(APTR, FlashOpenNvs,
    AROS_LHA(CONST_STRPTR, label, A0),
    AROS_LHA(ULONG, writable, D0),
    AROS_LHA(ULONG *, bytes, A1),
    LIBBASETYPEPTR, LIBBASE, 4, Flash)
{
    AROS_LIBFUNC_INIT
    struct P4FlashDiskExtent region;
    struct FlashNvsSession *session = NULL;
    int resolved;

    if (bytes)
        *bytes = 0;
    if (!label || !bytes)
        return NULL;

    ObtainSemaphore(&LIBBASE->nvsLock);
    ObtainSemaphore(&LIBBASE->lock);
    resolved = krnP4FlashNvsResolve((const char *)label, writable != 0, &region);
    ReleaseSemaphore(&LIBBASE->lock);
    if (resolved && region.size && !nvsRegionActive(LIBBASE, &region))
    {
        session = AllocVec(sizeof(*session), MEMF_PUBLIC | MEMF_CLEAR);
        if (session)
        {
            session->region = region;
            AddTail(&LIBBASE->nvsSessions, &session->node);
            *bytes = region.size;
        }
    }
    ReleaseSemaphore(&LIBBASE->nvsLock);
    return session;
    AROS_LIBFUNC_EXIT
}

AROS_LH1(void, FlashCloseNvs,
    AROS_LHA(APTR, handle, A0),
    LIBBASETYPEPTR, LIBBASE, 5, Flash)
{
    AROS_LIBFUNC_INIT
    struct FlashNvsSession *session;

    ObtainSemaphore(&LIBBASE->nvsLock);
    session = findNvsSession(LIBBASE, handle);
    if (session)
    {
        Remove(&session->node);
        FreeVec(session);
    }
    ReleaseSemaphore(&LIBBASE->nvsLock);
    AROS_LIBFUNC_EXIT
}

static int nvsContains(const struct FlashNvsSession *session,
                       ULONG offset, ULONG length)
{
    return offset <= session->region.size &&
           length <= session->region.size - offset;
}

AROS_LH4(LONG, FlashReadNvs,
    AROS_LHA(APTR, handle, A0),
    AROS_LHA(ULONG, offset, D0),
    AROS_LHA(APTR, data, A1),
    AROS_LHA(ULONG, bytes, D1),
    LIBBASETYPEPTR, LIBBASE, 6, Flash)
{
    AROS_LIBFUNC_INIT
    struct FlashNvsSession *session;
    LONG result = -1;

    ObtainSemaphore(&LIBBASE->nvsLock);
    session = findNvsSession(LIBBASE, handle);
    if (session && nvsContains(session, offset, bytes) && (!bytes || data))
    {
        if (!bytes)
            result = 0;
        else
        {
            ObtainSemaphore(&LIBBASE->lock);
            if (krnP4FlashCopy(session->region.base + offset, data, bytes))
                result = (LONG)bytes;
            ReleaseSemaphore(&LIBBASE->lock);
        }
    }
    ReleaseSemaphore(&LIBBASE->nvsLock);
    return result;
    AROS_LIBFUNC_EXIT
}

AROS_LH4(LONG, FlashProgramNvs,
    AROS_LHA(APTR, handle, A0),
    AROS_LHA(ULONG, offset, D0),
    AROS_LHA(CONST_APTR, data, A1),
    AROS_LHA(ULONG, bytes, D1),
    LIBBASETYPEPTR, LIBBASE, 7, Flash)
{
    AROS_LIBFUNC_INIT
    struct FlashNvsSession *session;
    LONG result = -1;

    ObtainSemaphore(&LIBBASE->nvsLock);
    session = findNvsSession(LIBBASE, handle);
    if (session && session->region.writable &&
        nvsContains(session, offset, bytes) &&
        !((offset | bytes) & (FLASH_NVS_PROGRAM_ALIGNMENT - 1)) &&
        (!bytes || data))
    {
        if (!bytes)
            result = 0;
        else
        {
            ObtainSemaphore(&LIBBASE->lock);
            if (krnP4FlashNvsProgram(session->region.base + offset, data, bytes))
                result = (LONG)bytes;
            ReleaseSemaphore(&LIBBASE->lock);
        }
    }
    ReleaseSemaphore(&LIBBASE->nvsLock);
    return result;
    AROS_LIBFUNC_EXIT
}

AROS_LH3(LONG, FlashEraseNvs,
    AROS_LHA(APTR, handle, A0),
    AROS_LHA(ULONG, offset, D0),
    AROS_LHA(ULONG, bytes, D1),
    LIBBASETYPEPTR, LIBBASE, 8, Flash)
{
    AROS_LIBFUNC_INIT
    struct FlashNvsSession *session;
    LONG result = -1;

    ObtainSemaphore(&LIBBASE->nvsLock);
    session = findNvsSession(LIBBASE, handle);
    if (session && session->region.writable &&
        nvsContains(session, offset, bytes) &&
        !((offset | bytes) & (FLASH_NVS_ERASE_SIZE - 1)))
    {
        if (!bytes)
            result = 0;
        else
        {
            ObtainSemaphore(&LIBBASE->lock);
            if (krnP4FlashNvsErase(session->region.base + offset, bytes))
                result = (LONG)bytes;
            ReleaseSemaphore(&LIBBASE->lock);
        }
    }
    ReleaseSemaphore(&LIBBASE->nvsLock);
    return result;
    AROS_LIBFUNC_EXIT
}
