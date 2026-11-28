#ifndef AROS_FRAMEBUFFER_H
#define AROS_FRAMEBUFFER_H

/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Optional platform framebuffer contract behind KATTR_FrameBufferOps
    Lang: english
*/

/*
 * A linear boot framebuffer can keep using KATTR_FrameBuffer and its
 * geometry attributes directly. A platform whose scanout surfaces differ
 * from what the graphics driver draws (double buffering at frame
 * boundaries, a rotated panel, cache maintenance the display DMA needs)
 * publishes this table instead. The graphics driver owns its logical
 * bitmaps; the kernel stays the only owner of scanout, cache maintenance
 * and the hand-over at frame boundaries.
 *
 * Every call takes the table it was found in as its first argument, so a
 * platform with more than one display can tell them apart.
 */

#include <exec/types.h>

#define KRN_FRAMEBUFFER_OPS_VERSION 1

struct KrnFrameBufferStats
{
    ULONG frames;           /* frames delivered to the panel */
    ULONG swaps;            /* surface exchanges at a frame boundary */
    ULONG faults;           /* DMA faults seen */
    ULONG rejects;          /* update requests refused */
    IPTR  active;           /* surface being scanned out */
    IPTR  pending;          /* surface queued for the next boundary, or 0 */
};

struct KrnFrameBufferOps
{
    ULONG version;          /* KRN_FRAMEBUFFER_OPS_VERSION */

    /* The logical surface the graphics driver draws */
    ULONG width;
    ULONG height;
    ULONG depth;
    ULONG bytes_per_pixel;
    ULONG logical_pitch;

    /* The physical scanout surfaces, for information only */
    IPTR  physical_front;
    IPTR  physical_back;
    IPTR  physical_size;

    /*
     * Copy a rectangle of the caller's logical surface and queue it for
     * display. TRUE means the pixels have been copied: the caller may
     * change or free its storage at once, though presentation may come
     * later. Task context.
     */
    BOOL (*update_rect)(struct KrnFrameBufferOps *ops, CONST_APTR logical,
                        IPTR logical_pitch, LONG x, LONG y,
                        LONG width, LONG height);

    /* Fill the whole surface with one pixel value. Task context. */
    BOOL (*clear)(struct KrnFrameBufferOps *ops, ULONG pixel);

    /* Counters for diagnostics. Any context. */
    VOID (*get_stats)(struct KrnFrameBufferOps *ops,
                      struct KrnFrameBufferStats *stats);

    /*
     * Wait, bounded, until everything queued so far is on the panel.
     * Not needed after ordinary drawing. Task context.
     */
    BOOL (*flush)(struct KrnFrameBufferOps *ops);
};

#endif /* AROS_FRAMEBUFFER_H */
