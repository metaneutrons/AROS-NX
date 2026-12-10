/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <exec/execbase.h>
#include <proto/exec.h>
#include "dma.h"
#include "memory.h"
#include "registers.h"

/* 128-byte alignment: PSRAM lines are invalidated whole, and L2 may use
 * 128-byte lines (kernel_cache.c refuses a partial line). */
#define P4HOST_CACHE_LINE 128UL
static struct P4HostDMADesc descriptors[P4HOST_DMA_COUNT]
    __attribute__((aligned(128)));
typedef char p4host_dma_descriptor_must_be_64_bytes[
    sizeof(struct P4HostDMADesc) == 64 ? 1 : -1];
static UBYTE bounce[P4HOST_DMA_MAX] __attribute__((aligned(128)));
static BOOL cache_ready;
/* Sticky until CPU zeros have been written back after proven DMA idle. This
 * belongs to the single permanent motor, not a client request or its lifetime.
 * A failed reset must preserve it even when the client has already returned. */
static ULONG tx_residue;

static BOOL dma_owned(struct P4SDMMCHost *host)
{
    return host && host->lock.ss_Owner == FindTask(NULL);
}

static ULONG dma_read(ULONG offset)
{
    return *(volatile ULONG *)(IPTR)(P4_SDMMC_BASE + offset);
}

static void dma_write(ULONG offset, ULONG value)
{
    *(volatile ULONG *)(IPTR)(P4_SDMMC_BASE + offset) = value;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

/* Both elapsed time and finite polls bound a stopped-timer failure. */
static BOOL dma_wait(struct P4SDMMCHost *host, ULONG offset, ULONG mask)
{
    ULONG started = host->now_us(), polls = 1000000UL;
    for (;;)
    {
        if (!p4host_budget_ok(host))
            return FALSE;
        if (!(dma_read(offset) & mask))
            return TRUE;
        if (!--polls || (ULONG)(host->now_us() - started) >= 250000UL)
            return FALSE;
    }
}

static BOOL dma_settle(struct P4SDMMCHost *host)
{
    ULONG started = host->now_us(), polls = 1000000UL;
    /* FIFO reset needs two system clocks and two card clocks. Preserve the
     * qualified 20-us margin at 400 kHz, including after CMD18 completion. */
    while ((ULONG)(host->now_us() - started) < 20UL)
        if (!--polls || !p4host_budget_ok(host))
            return FALSE;
    return p4host_budget_ok(host);
}

/*
 * Cache maintenance goes through exec, whose ESP32-P4 CachePreDMA() and
 * CachePostDMA() drive the ROM routines under the kernel's lock: on SMP the
 * maintenance unit is shared with graphics and every other memory user.
 * Both round the range out to whole cache lines.
 */
static ULONG dma_lines(ULONG length)
{
    return (length + P4HOST_CACHE_LINE - 1) & ~(P4HOST_CACHE_LINE - 1);
}

static BOOL dma_writeback(APTR address, ULONG length)
{
    ULONG done;

    length = dma_lines(length);
    done = length;
    BOOL ok = CachePreDMA(address, &done, DMA_ReadFromRAM) != NULL &&
              done >= length;
    __asm__ volatile("fence rw, rw" ::: "memory");
    return ok;
}

/* Drop the range's lines without writing them back: a bus master has just
 * written it. CachePostDMA() reports a failed invalidation itself. */
static void dma_invalidate(APTR address, ULONG length)
{
    ULONG done = dma_lines(length);
    CachePostDMA(address, &done, 0);
    __asm__ volatile("fence rw, rw" ::: "memory");
}

static BOOL dma_cache_available(void)
{
    cache_ready = SysBase != NULL;
    return cache_ready;
}

void p4host_dma_init(struct P4SDMMCHost *host)
{
    /* Resolve cache maintenance only on the first owned transfer. */
    cache_ready = FALSE;
    tx_residue = 0;
    host->dma_desc = descriptors;
    host->bounce = bounce;
    host->dma_data = NULL;
    host->dma_length = 0;
    host->dma_writing = FALSE;
    host->dma_faulted = TRUE; /* Physical reset must establish idle first. */
}

BOOL p4host_dma_scrub_idle(struct P4SDMMCHost *host)
{
    ULONG rounded;
    if (!dma_owned(host) ||
        (dma_read(P4SD_CTRL) & (P4SD_CTRL_DMA_ENABLE |
                               P4SD_CTRL_DMA_RESET | P4SD_CTRL_FIFO_RESET)) ||
        (dma_read(P4SD_BMOD) & (P4SD_BMOD_DE | P4SD_BMOD_SWR)))
        return FALSE;
    if (!tx_residue)
        return TRUE;
    if (tx_residue > P4HOST_DMA_MAX ||
        (!cache_ready && !dma_cache_available()))
        return FALSE;
    rounded = (tx_residue + 63UL) & ~63UL;
    /* Once quiescence has been established, an expired operation budget must
     * not skip bounded CPU/cache cleanup or leave secret bytes in RAM. */
    p4host_zero(bounce, rounded);
    if (!dma_writeback(bounce, rounded))
        return FALSE;
    tx_residue = 0;
    return TRUE;
}

BOOL p4host_fifo_reset(struct P4SDMMCHost *host)
{
    if (!dma_owned(host) || !p4host_budget_ok(host))
        return FALSE;
    if ((dma_read(P4SD_CTRL) & P4SD_CTRL_DMA_ENABLE) ||
        (dma_read(P4SD_BMOD) & P4SD_BMOD_DE))
        return FALSE;
    dma_write(P4SD_CTRL, dma_read(P4SD_CTRL) | P4SD_CTRL_FIFO_RESET);
    return dma_wait(host, P4SD_CTRL, P4SD_CTRL_FIFO_RESET) && dma_settle(host);
}

BOOL p4host_dma_reset(struct P4SDMMCHost *host)
{
    if (!dma_owned(host))
        return FALSE;
    if (!p4host_budget_ok(host))
        goto failed;
    dma_write(P4SD_BMOD, dma_read(P4SD_BMOD) | P4SD_BMOD_SWR);
    if (!dma_wait(host, P4SD_BMOD, P4SD_BMOD_SWR))
        goto failed;
    dma_write(P4SD_CTRL, dma_read(P4SD_CTRL) | P4SD_CTRL_DMA_RESET);
    if (!dma_wait(host, P4SD_CTRL, P4SD_CTRL_DMA_RESET))
        goto failed;
    dma_write(P4SD_IDSTS, 0xffffffffUL);
    dma_write(P4SD_CTRL, dma_read(P4SD_CTRL) &
              ~(P4SD_CTRL_DMA_ENABLE | P4SD_CTRL_USE_INTERNAL_DMA));
    dma_write(P4SD_BMOD, 0);
    if (!p4host_fifo_reset(host) || !p4host_dma_scrub_idle(host))
        goto failed;
    host->dma_data = NULL;
    host->dma_length = 0;
    host->dma_writing = FALSE;
    host->dma_faulted = FALSE;
    return TRUE;
failed:
    /* Do not discard the possible bus-master destination or advertise idle
     * when a hardware reset has not completed. Both clients must re-enumerate. */
    host->dma_faulted = TRUE;
    host->invalidate(host);
    return FALSE;
}

BOOL p4host_dma_prepare(struct P4SDMMCHost *host, UBYTE *data,
                       ULONG length, BOOL writing)
{
    ULONG index, offset = 0, count;
    if (!dma_owned(host) || !p4host_budget_ok(host) || !data || !length ||
        length > P4HOST_DMA_MAX ||
        (IPTR)data > (IPTR)-1 - length ||
        (writing != FALSE && writing != TRUE) || host->dma_length ||
        host->dma_faulted)
        return FALSE;
    /* An input inside bounce would be erased by recovery of previous residue
     * and could hide an untracked caller-side pre-copy. ABI8 forbids TX alias. */
    if (writing && (IPTR)data < (IPTR)bounce + sizeof(bounce) &&
        (IPTR)bounce < (IPTR)data + length)
        return FALSE;
    if (!cache_ready && !dma_cache_available())
        return FALSE;
    if (!p4host_dma_reset(host))
        return FALSE;
    /* All bus-master memory is permanent. A timed-out reset must not leave
     * DMA writing a client buffer which its caller may release on error.
     * This also keeps rounded cache maintenance away from client neighbours. */
    if (writing)
    {
        if (length > tx_residue)
            tx_residue = length;
        p4host_move(bounce, data, length);
    }
    count = (length + P4HOST_DMA_SEGMENT - 1) / P4HOST_DMA_SEGMENT;
    /* The last descriptor terminates the chain. Each descriptor occupies
     * its own cache line, so inactive entries need no cache maintenance. */
    p4host_zero(descriptors, count * sizeof(descriptors[0]));
    for (index = 0; index < count; ++index)
    {
        ULONG bytes = length - offset;
        struct P4HostDMADesc *desc = &descriptors[index];
        if (bytes > P4HOST_DMA_SEGMENT)
            bytes = P4HOST_DMA_SEGMENT;
        desc->control = P4HOST_DESC_CHAIN | P4HOST_DESC_OWN;
        if (!index)
            desc->control |= P4HOST_DESC_FIRST;
        if (index + 1 == count)
            desc->control |= P4HOST_DESC_LAST;
        desc->size = bytes;
        desc->buffer = (ULONG)(IPTR)(bounce + offset);
        desc->next = index + 1 == count ? 0 :
                      (ULONG)(IPTR)&descriptors[index + 1];
        offset += bytes;
    }
    if (!dma_writeback(descriptors, count * sizeof(descriptors[0])) ||
        !dma_writeback(bounce, (length + 63UL) & ~63UL) ||
        !p4host_budget_ok(host))
    {
        /* DMA has not been enabled; reset above already established idle. */
        if (!p4host_dma_scrub_idle(host))
        {
            host->dma_faulted = TRUE;
            host->invalidate(host);
        }
        return FALSE;
    }
    host->dma_data = data;
    host->dma_length = length;
    host->dma_writing = writing;
    dma_write(P4SD_DBADDR, (ULONG)(IPTR)descriptors);
    dma_write(P4SD_IDINTEN, 0);
    dma_write(P4SD_CTRL, dma_read(P4SD_CTRL) | P4SD_CTRL_DMA_ENABLE |
              P4SD_CTRL_USE_INTERNAL_DMA);
    dma_write(P4SD_BMOD, P4SD_BMOD_DE | P4SD_BMOD_FB | P4SD_BMOD_PBL_8);
    dma_write(P4SD_PLDMND, 1);
    return TRUE;
}

BOOL p4host_dma_ready(struct P4SDMMCHost *host, ULONG length)
{
    ULONG count;
    if (!dma_owned(host) || !p4host_budget_ok(host) || host->dma_faulted || !cache_ready || !length ||
        length > P4HOST_DMA_MAX || length != host->dma_length)
        return FALSE;
    count = (length + P4HOST_DMA_SEGMENT - 1) / P4HOST_DMA_SEGMENT;
    dma_invalidate(descriptors, count * sizeof(descriptors[0]));
    return p4host_budget_ok(host) &&
            !(descriptors[count - 1].control & P4HOST_DESC_OWN);
}

BOOL p4host_dma_complete(struct P4SDMMCHost *host, UBYTE *data, ULONG length)
{
    ULONG index, count;
    if (!dma_owned(host) || !p4host_budget_ok(host) || host->dma_faulted || !cache_ready || !length ||
        length > P4HOST_DMA_MAX || length != host->dma_length ||
        data != host->dma_data)
        return FALSE;
    count = (length + P4HOST_DMA_SEGMENT - 1) / P4HOST_DMA_SEGMENT;
    dma_invalidate(descriptors, count * sizeof(descriptors[0]));
    if (dma_read(P4SD_IDSTS) & P4SD_IDSTS_ERRORS)
        return FALSE;
    for (index = 0; index < count; ++index)
        if ((descriptors[index].control & P4HOST_DESC_OWN) ||
            ((descriptors[index].control & P4HOST_DESC_LAST) != 0) !=
             (index + 1 == count))
            return FALSE;
    if (!p4host_budget_ok(host))
        return FALSE;
    dma_write(P4SD_BMOD, 0);
    dma_write(P4SD_CTRL, dma_read(P4SD_CTRL) &
              ~(P4SD_CTRL_DMA_ENABLE | P4SD_CTRL_USE_INTERNAL_DMA));
    if (!p4host_fifo_reset(host))
        return FALSE;
    if (host->dma_writing)
    {
        if (!p4host_dma_scrub_idle(host))
            return FALSE;
    }
    else
    {
        dma_invalidate(bounce, (length + 63UL) & ~63UL);
        if (!p4host_budget_ok(host))
            return FALSE;
        if (data != bounce)
            p4host_move(data, bounce, length);
    }
    if (!p4host_budget_ok(host))
        return FALSE;
    host->dma_data = NULL;
    host->dma_length = 0;
    host->dma_writing = FALSE;
    return TRUE;
}

void p4host_dma_inspect(struct P4SDMMCHost *host)
{
    if (dma_owned(host) && cache_ready)
        dma_invalidate(descriptors, sizeof(descriptors));
}
