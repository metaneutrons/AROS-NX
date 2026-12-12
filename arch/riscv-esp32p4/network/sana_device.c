/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <aros/asmcall.h>
#include <aros/io.h>
#include <aros/macros.h>
#include <aros/debug.h>
#include <exec/errors.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <exec/tasks.h>
#include <stddef.h>
#include <proto/exec.h>
#include <utility/tagitem.h>
#include <devices/newstyle.h>

#include "device_bridge.h"
#include "sana_device.h"
#include "scan_projection.h"
#include "association_options.h"
#include "auth_policy.h"

#include LC_LIBDEFS_FILE

struct ExecBase *SysBase;

#define P4WLAN_TAG_LIMIT 128u

static const UWORD p4wlan_supported_commands[] = {
    S2_DEVICEQUERY,
    S2_GETSTATIONADDRESS,
    S2_CONFIGINTERFACE,
    S2_BROADCAST,
    S2_MULTICAST,
    S2_GETGLOBALSTATS,
    S2_ONEVENT,
    S2_ONLINE,
    S2_OFFLINE,
    S2_GETNETWORKS,
    S2_GETWIRELESSCAPS,
    S2_SETOPTIONS,
    S2_GETNETWORKINFO,
    CMD_READ,
    CMD_WRITE,
    CMD_FLUSH,
    NSCMD_DEVICEQUERY,
    0
};

static BOOL p4wlan_mac_valid(const UBYTE *mac)
{
    ULONG i;
    UBYTE nonzero = 0;
    for (i = 0; i < 6; ++i)
        nonzero |= mac[i];
    return nonzero != 0 && (mac[0] & 1u) == 0;
}

static BOOL p4wlan_mac_equal(const UBYTE *a, const UBYTE *b)
{
    ULONG i;
    UBYTE different = 0;
    for (i = 0; i < 6; ++i)
        different |= (UBYTE)(a[i] ^ b[i]);
    return different == 0;
}

static void p4wlan_copy_bytes(UBYTE *dst, const UBYTE *src, ULONG length)
{
    ULONG i;
    for (i = 0; i < length; ++i)
        dst[i] = src[i];
}

static void p4wlan_zero_bytes(UBYTE *dst, ULONG length)
{
    ULONG i;
    for (i = 0; i < length; ++i)
        dst[i] = 0;
}

static void p4wlan_wipe_bytes(UBYTE *data, ULONG length)
{
    volatile UBYTE *bytes = data;
    while (length--)
        *bytes++ = 0;
}

static BOOL p4wlan_copy_open_tags(struct p4wlan_opener *opener,
                                  const struct TagItem *tags)
{
    ULONG visited = 0;
    BOOL terminated = FALSE;

    if (!tags)
        return FALSE;

    while (tags && visited < P4WLAN_TAG_LIMIT) {
        ULONG tag = tags->ti_Tag;
        IPTR data = tags->ti_Data;
        ++tags;
        ++visited;

        if (tag == TAG_DONE) {
            terminated = TRUE;
            break;
        }
        if (tag == TAG_IGNORE)
            continue;
        if (tag == TAG_MORE) {
            tags = (const struct TagItem *)data;
            continue;
        }
        if (tag == TAG_SKIP) {
            IPTR address = (IPTR)tags;
            IPTR max_address = ~(IPTR)0;
            IPTR skip = (IPTR)data;
            if (skip > (max_address - address) / sizeof(*tags) ||
                skip > P4WLAN_TAG_LIMIT - visited)
                return FALSE;
            tags = (const struct TagItem *)(address + skip * sizeof(*tags));
            visited += (ULONG)skip;
            continue;
        }

        switch (tag) {
        case S2_CopyToBuff:
            opener->copy_to = (p4wlan_copy_fn)data;
            break;
        case S2_CopyToBuff16:
            opener->copy_to16 = (p4wlan_copy_fn)data;
            break;
        case S2_CopyToBuff32:
            opener->copy_to32 = (p4wlan_copy_fn)data;
            break;
        case S2_CopyFromBuff:
            opener->copy_from = (p4wlan_copy_fn)data;
            break;
        case S2_CopyFromBuff16:
            opener->copy_from16 = (p4wlan_copy_fn)data;
            break;
        case S2_CopyFromBuff32:
            opener->copy_from32 = (p4wlan_copy_fn)data;
            break;
        case S2_PacketFilter:
            opener->filter = (struct Hook *)data;
            break;
        default:
            break;
        }
    }

    return terminated &&
           (opener->copy_to || opener->copy_to16 || opener->copy_to32) &&
           (opener->copy_from || opener->copy_from16 || opener->copy_from32);
}

static p4wlan_copy_fn p4wlan_rx_copy(struct p4wlan_opener *opener)
{
    if (opener->copy_to16)
        return opener->copy_to16;
    if (opener->copy_to)
        return opener->copy_to;
    return opener->copy_to32;
}

static p4wlan_copy_fn p4wlan_tx_copy(struct p4wlan_opener *opener)
{
    if (opener->copy_from32)
        return opener->copy_from32;
    if (opener->copy_from16)
        return opener->copy_from16;
    return opener->copy_from;
}

static struct p4wlan_opener *p4wlan_find_opener_locked(
    struct p4wlan_unit *unit, APTR candidate)
{
    struct MinNode *node;
    for (node = unit->openers.mlh_Head; node->mln_Succ;
         node = node->mln_Succ) {
        struct p4wlan_opener *opener =
            (struct p4wlan_opener *)((UBYTE *)node -
                offsetof(struct p4wlan_opener, unit_node));
        if ((APTR)opener == candidate && !opener->closing)
            return opener;
    }
    return NULL;
}

static void p4wlan_add_done_locked(struct MinList *done,
                                   struct p4wlan_request *item,
                                   BYTE error, ULONG wire_error)
{
    item->state = P4WLAN_REQUEST_COMPLETING;
    item->completion_error = error;
    item->completion_wire = wire_error;
    item->completion_sets_length = FALSE;
    ADDTAIL((struct List *)done, (struct Node *)&item->done_node);
}

static struct p4wlan_request *p4wlan_first_done(struct MinList *done)
{
    if (IsMinListEmpty(done))
        return NULL;
    return (struct p4wlan_request *)((UBYTE *)done->mlh_Head -
        offsetof(struct p4wlan_request, done_node));
}

static void p4wlan_finish_request(struct p4wlan_unit *unit,
                                  struct p4wlan_request *item)
{
    struct IOSana2Req *request = item->request;
    struct p4wlan_opener *opener = item->opener;
    BYTE error = item->completion_error;
    ULONG wire_error = item->completion_wire;
    BOOL set_length = item->completion_sets_length;
    ULONG length = item->completion_length;
    struct Task *signal_task = NULL;
    ULONG signal_mask = 0;

    /* Remove the descriptor before ReplyMsg so immediate IO reuse cannot
     * observe stale ownership. Keep the opener ref until ReplyMsg returns so
     * Close cannot free request-owned context while it is still being sent. */
    ObtainSemaphore(&unit->lock);
    REMOVE((struct Node *)&item->owner_node);
    if (opener->request_count)
        --opener->request_count;
    if (unit->request_count)
        --unit->request_count;
    if (item->kind == P4WLAN_REQUEST_READ) {
        if (opener->read_count)
            --opener->read_count;
        if (unit->read_count)
            --unit->read_count;
    } else if (item->kind == P4WLAN_REQUEST_WRITE) {
        if (opener->write_count)
            --opener->write_count;
        if (unit->write_count)
            --unit->write_count;
    } else if (item->kind == P4WLAN_REQUEST_EVENT) {
        if (opener->event_count)
            --opener->event_count;
        if (unit->event_count)
            --unit->event_count;
    } else if (item->kind == P4WLAN_REQUEST_SCAN) {
        if (unit->scan_count)
            --unit->scan_count;
    }
    ReleaseSemaphore(&unit->lock);

    request->ios2_Req.io_Error = error;
    request->ios2_WireError = wire_error;
    if (set_length)
        request->ios2_DataLength = length;
    ReplyMsg(&request->ios2_Req.io_Message);

    ObtainSemaphore(&unit->lock);
    if (opener->refs)
        --opener->refs;
    if (opener->closing && opener->close_waiter && opener->refs == 1) {
        signal_task = opener->close_task;
        signal_mask = opener->close_signal;
    }
    if (signal_task && signal_mask)
        Signal(signal_task, signal_mask);
    ReleaseSemaphore(&unit->lock);

    FreeVec(item);
}

static void p4wlan_finish_done(struct p4wlan_unit *unit, struct MinList *done)
{
    struct p4wlan_request *item;
    while ((item = p4wlan_first_done(done)) != NULL) {
        REMOVE((struct Node *)&item->done_node);
        p4wlan_finish_request(unit, item);
    }
}

static void p4wlan_queue_done_locked(struct p4wlan_unit *unit,
                                     struct p4wlan_opener *opener,
                                     struct p4wlan_request *item,
                                     struct MinList *done,
                                     BYTE error, ULONG wire_error)
{
    (void)unit;
    (void)opener;
    if (item->state == P4WLAN_REQUEST_COMPLETING)
        return;
    if ((item->kind == P4WLAN_REQUEST_WRITE ||
         item->kind == P4WLAN_REQUEST_SCAN) &&
        item->state == P4WLAN_REQUEST_QUEUED)
        REMOVE((struct Node *)&item->write_node);
    p4wlan_add_done_locked(done, item, error, wire_error);
}

/* Both attempt and committed-link pins use Close's existing drain. This
 * helper is called under unit->lock, never by taking client_lock in reverse. */
static void p4wlan_drop_pin_locked(struct p4wlan_unit *unit,
                                   struct p4wlan_opener *opener)
{
    (void)unit;
    if (opener->refs) --opener->refs;
    if (opener->closing && opener->close_waiter && opener->refs == 1 &&
        opener->close_task && opener->close_signal)
        Signal(opener->close_task, opener->close_signal);
}

static void p4wlan_retire_association_locked(struct p4wlan_association *attempt)
{
    p4wlan_drop_pin_locked(attempt->unit, attempt->opener);
    p4wlan_wipe_bytes((UBYTE *)attempt, sizeof(*attempt));
    FreeVec(attempt);
}

static void p4wlan_invalidate_selection_locked(struct p4wlan_unit *unit)
{
    if (unit->link_committed || unit->active_association)
        unit->teardown_pending = TRUE;
    unit->teardown_notify = FALSE;
    /* Saturation is permanent: no old token may become valid after wrap. */
    if (unit->selection_token != ~(ULONG)0) ++unit->selection_token;
    if (unit->active_association)
        unit->active_association->cancelled = TRUE;
    if (unit->pending_association) {
        p4wlan_retire_association_locked(unit->pending_association);
        unit->pending_association = NULL;
    }
    unit->link_committed = FALSE;
    unit->pending_events &= ~S2EVENT_CONNECT;
    p4wlan_wipe_bytes((UBYTE *)&unit->link_info, sizeof(unit->link_info));
    if (unit->link_opener) {
        p4wlan_drop_pin_locked(unit, unit->link_opener);
        unit->link_opener = NULL;
    }
}

/* A newer attempt replaces the current selection and any committed link. */
static void p4wlan_replace_selection_locked(struct p4wlan_unit *unit)
{
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    if (unit->link_committed)
        bug("[WiFiRetire] k=%lu s=%lu d=%lu\n", 5UL, 0UL, 0UL);
#endif
    p4wlan_invalidate_selection_locked(unit);
}

static void p4wlan_cancel_opener_association_locked(struct p4wlan_unit *unit,
                                                    struct p4wlan_opener *opener)
{
    if ((unit->pending_association &&
         unit->pending_association->opener == opener) ||
        unit->link_opener == opener ||
        (unit->active_association &&
         unit->active_association->opener == opener &&
         unit->active_association->token == unit->selection_token))
    {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        if (unit->link_committed && unit->link_opener == opener)
            bug("[WiFiRetire] k=%lu s=%lu d=%lu\n", 1UL, 0UL, 0UL);
#endif
        p4wlan_replace_selection_locked(unit);
    }
    else if (unit->active_association &&
             unit->active_association->opener == opener)
        unit->active_association->cancelled = TRUE;
}

static void p4wlan_flush_opener_locked(struct p4wlan_unit *unit,
                                       struct p4wlan_opener *opener,
                                       struct MinList *done,
                                       BYTE error, ULONG wire_error,
                                       BOOL flush_events)
{
    struct MinNode *node = opener->requests.mlh_Head;
    p4wlan_cancel_opener_association_locked(unit, opener);
    while (node->mln_Succ) {
        struct MinNode *next = node->mln_Succ;
        struct p4wlan_request *item =
            (struct p4wlan_request *)((UBYTE *)node -
                offsetof(struct p4wlan_request, owner_node));
        if (item->state == P4WLAN_REQUEST_ACTIVE) {
            item->cancelled = TRUE;
        } else if (item->state == P4WLAN_REQUEST_QUEUED &&
                   (item->kind != P4WLAN_REQUEST_EVENT || flush_events)) {
            p4wlan_queue_done_locked(unit, opener, item, done, error,
                                     wire_error);
        }
        node = next;
    }
}

static void p4wlan_flush_all_locked(struct p4wlan_unit *unit,
                                    struct MinList *done,
                                    BYTE error, ULONG wire_error,
                                    BOOL flush_events)
{
    struct MinNode *node;
    for (node = unit->openers.mlh_Head; node->mln_Succ;
         node = node->mln_Succ) {
        struct p4wlan_opener *opener =
            (struct p4wlan_opener *)((UBYTE *)node -
                offsetof(struct p4wlan_opener, unit_node));
        p4wlan_flush_opener_locked(unit, opener, done, error, wire_error,
                                   flush_events);
    }
}

static void p4wlan_event_locked(struct p4wlan_unit *unit, ULONG event,
                                struct MinList *done)
{
    const ULONG edge_events = S2EVENT_CONNECT | S2EVENT_DISCONNECT;
    ULONG consumed = 0;
    struct MinNode *onode;

    /* CONNECT and DISCONNECT describe opposite observed link edges. A newer
     * edge supersedes an older one that no S2_ONEVENT request consumed. */
    if (event & S2EVENT_CONNECT)
        unit->pending_events &= ~S2EVENT_DISCONNECT;
    if (event & S2EVENT_DISCONNECT)
        unit->pending_events &= ~S2EVENT_CONNECT;

    for (onode = unit->openers.mlh_Head; onode->mln_Succ;
         onode = onode->mln_Succ) {
        struct p4wlan_opener *opener =
            (struct p4wlan_opener *)((UBYTE *)onode -
                offsetof(struct p4wlan_opener, unit_node));
        struct MinNode *rnode;
        for (rnode = opener->requests.mlh_Head; rnode->mln_Succ;
             rnode = rnode->mln_Succ) {
            struct p4wlan_request *item =
                (struct p4wlan_request *)((UBYTE *)rnode -
                    offsetof(struct p4wlan_request, owner_node));
            if (item->kind == P4WLAN_REQUEST_EVENT &&
                item->state == P4WLAN_REQUEST_QUEUED &&
                (item->event_mask & event)) {
                item->state = P4WLAN_REQUEST_COMPLETING;
                item->completion_error = 0;
                item->completion_wire = item->event_mask & event;
                item->completion_sets_length = FALSE;
                consumed |= item->completion_wire;
                ADDTAIL((struct List *)done,
                        (struct Node *)&item->done_node);
            }
        }
    }

    /* The control call that observes a link transition can complete before
     * the caller rearms S2_ONEVENT. Preserve an unconsumed edge until a later
     * request asks for it. Administrative ONLINE/OFFLINE are state, not edges. */
    unit->pending_events |= (event & ~consumed) & edge_events;
}

/* Leaving is interface-wide: retire the selection and any committed link.
 * The owner performs the deferred disconnect, and reports DISCONNECT only
 * if there was a link. */
static void p4wlan_begin_teardown_locked(struct p4wlan_unit *unit)
{
    BOOL had_link = unit->link_committed;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    if (had_link)
        bug("[WiFiRetire] k=%lu s=%lu d=%lu\n", 2UL, 0UL, 0UL);
#endif
    p4wlan_invalidate_selection_locked(unit);
    unit->teardown_pending = TRUE;
    unit->teardown_notify = had_link;
}

/* A confirmed link observer, not an administrative stop or failed attempt.
 * Publish after invalidation so the DISCONNECT latch is not erased. */
static void p4wlan_link_lost_locked(struct p4wlan_unit *unit,
                                    struct MinList *done)
{
    p4wlan_invalidate_selection_locked(unit);
    p4wlan_event_locked(unit, S2EVENT_DISCONNECT, done);
}

static BOOL p4wlan_event_mask_valid(ULONG event_mask)
{
    const ULONG supported = S2EVENT_ONLINE | S2EVENT_OFFLINE |
                            S2EVENT_CONNECT | S2EVENT_DISCONNECT;
    return event_mask != 0 && (event_mask & ~supported) == 0;
}

/* Called with unit->lock held. ONLINE/OFFLINE are current administrative
 * state; CONNECT/DISCONNECT are separately latched link observations. */
static ULONG p4wlan_event_ready_locked(struct p4wlan_unit *unit,
                                      ULONG event_mask)
{
    ULONG state_event = unit->online ? S2EVENT_ONLINE : S2EVENT_OFFLINE;
    ULONG latched = event_mask & unit->pending_events &
                    (S2EVENT_CONNECT | S2EVENT_DISCONNECT);
    unit->pending_events &= ~latched;
    return (event_mask & state_event) | latched;
}

/* TRUE means the request has completed immediately (either with a supported
 * event or a precise unsupported-mask error); FALSE means it should be parked. */
static BOOL p4wlan_onevent_immediate_locked(struct p4wlan_unit *unit,
                                             struct p4wlan_opener *opener,
                                             struct IOSana2Req *request,
                                             ULONG event_mask)
{
    if (!p4wlan_event_mask_valid(event_mask)) {
        request->ios2_Req.io_Error = S2ERR_NOT_SUPPORTED;
        request->ios2_WireError = S2WERR_BAD_EVENT;
        return TRUE;
    }

    request->ios2_WireError = p4wlan_event_ready_locked(unit, event_mask);
    return request->ios2_WireError != 0;
}

static void p4wlan_online_locked(struct p4wlan_unit *unit,
                                 struct MinList *done)
{
    if (!unit->online) {
        unit->online = TRUE;
        p4wlan_event_locked(unit, S2EVENT_ONLINE, done);
    }
}

static void p4wlan_configure_interface_locked(struct p4wlan_unit *unit,
                                               struct MinList *done)
{
    unit->configured = TRUE;
    p4wlan_online_locked(unit, done);
}

static void p4wlan_set_offline_locked(struct p4wlan_unit *unit,
                                      struct MinList *done,
                                      BOOL hardware_stopped)
{
    BOOL changed = unit->online;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    if (unit->link_committed)
        bug("[WiFiRetire] k=%lu s=%lu d=%lu\n", 4UL, 0UL, 0UL);
#endif
    unit->online = FALSE;
    p4wlan_invalidate_selection_locked(unit);
    /* Administrative shutdown is not proof of link loss, but an old CONNECT
     * hint must not be returned after the interface has gone offline. Do not
     * synthesize DISCONNECT here; only a confirmed link observer may do that. */
    unit->pending_events &= ~S2EVENT_CONNECT;
    if (hardware_stopped)
        unit->hardware_ready = FALSE;
    if (changed)
        p4wlan_event_locked(unit, S2EVENT_OFFLINE, done);
    p4wlan_flush_all_locked(unit, done, S2ERR_OUTOFSERVICE,
                            S2WERR_UNIT_OFFLINE, TRUE);
}

static struct p4wlan_request *p4wlan_alloc_request(
    struct p4wlan_opener *opener, struct IOSana2Req *request, ULONG kind)
{
    struct p4wlan_request *item =
        AllocVec(sizeof(*item), MEMF_PUBLIC | MEMF_CLEAR);
    if (!item)
        return NULL;
    item->opener = opener;
    item->request = request;
    item->kind = kind;
    item->state = P4WLAN_REQUEST_QUEUED;
    return item;
}

static BOOL p4wlan_has_work_hooks(const struct P4WifiBase *radio)
{
    return radio && radio->bridge_size >= sizeof(*radio);
}

static void p4wlan_enqueue_locked(struct p4wlan_unit *unit,
                                  struct p4wlan_opener *opener,
                                  struct p4wlan_request *item)
{
    ADDTAIL((struct List *)&opener->requests,
            (struct Node *)&item->owner_node);
    ++opener->refs;
    ++opener->request_count;
    ++unit->request_count;
    if (item->kind == P4WLAN_REQUEST_READ) {
        ++opener->read_count;
        ++unit->read_count;
    } else if (item->kind == P4WLAN_REQUEST_WRITE) {
        ++opener->write_count;
        ++unit->write_count;
        ADDTAIL((struct List *)&unit->write_queue,
                (struct Node *)&item->write_node);
    } else if (item->kind == P4WLAN_REQUEST_SCAN) {
        ++unit->scan_count;
        ADDTAIL((struct List *)&unit->scan_queue,
                (struct Node *)&item->write_node);
    } else if (item->kind == P4WLAN_REQUEST_EVENT) {
        ++opener->event_count;
        ++unit->event_count;
    }
    if ((item->kind == P4WLAN_REQUEST_WRITE || item->kind == P4WLAN_REQUEST_SCAN)
        && p4wlan_has_work_hooks(unit->radio) && unit->radio->notify_work)
        unit->radio->notify_work(unit->radio,
            item->kind == P4WLAN_REQUEST_WRITE ? item->capacity : 0);
    item->request->ios2_Req.io_Flags &= (UBYTE)~IOF_QUICK;
    item->request->ios2_Req.io_Message.mn_Node.ln_Type = NT_MESSAGE;
}

static void p4wlan_term_io(struct IOSana2Req *request)
{
    if (!(request->ios2_Req.io_Flags & IOF_QUICK))
        ReplyMsg(&request->ios2_Req.io_Message);
}

static BOOL p4wlan_resource_valid(struct P4WifiBase *radio)
{
    return radio && radio->bridge_abi == P4_WIFI_DEVICE_BRIDGE_ABI &&
           radio->bridge_size >= P4_WIFI_ABI12_PREFIX_SIZE && radio->attach &&
           radio->detach && radio->send_frame && radio->scan && radio->associate &&
           radio->disconnect && radio->maintenance_request &&
           radio->maintenance_poll && radio->maintenance_release &&
           radio->maintenance_discover && radio->maintenance_discovery_poll &&
           radio->maintenance_fence;
}

static void p4wlan_run_ready_waiters_locked(struct p4wlan_unit *unit,
                                            struct MinList *done);

static void p4wlan_ready_callback(APTR client, const UBYTE *mac)
{
    struct p4wlan_unit *unit = client;
    struct MinList done;
    if (!unit || !mac || !p4wlan_mac_valid(mac)) {
        if (unit)
            __sync_lock_test_and_set(&unit->callback_fault, TRUE);
        return;
    }

    /* attach invokes ready synchronously from Open under Forbid; never wait
     * there. From the owner task, wait for this short metadata lock as the
     * stopped callback does: no unit holder calls back into the bridge. */
    if (!AttemptSemaphore(&unit->lock)) {
        if (unit->attaching) {
            __sync_lock_test_and_set(&unit->callback_fault, TRUE);
            return;
        }
        ObtainSemaphore(&unit->lock);
    }
    NEWLIST(&done);
    if (unit->hardware_ready && !p4wlan_mac_equal(unit->mac, mac)) {
        unit->hardware_ready = FALSE;
        __sync_lock_test_and_set(&unit->callback_fault, TRUE);
    } else {
        p4wlan_copy_bytes(unit->mac, mac, 6);
        unit->hardware_ready = TRUE;
        unit->radio_stopped = FALSE;
    }
    p4wlan_run_ready_waiters_locked(unit, &done);
    ReleaseSemaphore(&unit->lock);
    p4wlan_finish_done(unit, &done);
}

static void p4wlan_stopped_callback(APTR client)
{
    struct p4wlan_unit *unit = client;
    struct MinList done;
    if (!unit)
        return;
    NEWLIST(&done);
    /* Owner callbacks may wait only for this short metadata lock. No unit
     * holder calls back into the bridge, and Close never takes client_lock. */
    ObtainSemaphore(&unit->lock);
    unit->radio_stopped = TRUE;
    /* Also retires station commands that were waiting for ready. */
    p4wlan_set_offline_locked(unit, &done, TRUE);
    ReleaseSemaphore(&unit->lock);
    p4wlan_finish_done(unit, &done);
}

static BOOL p4wlan_frame_callback(APTR client, const UBYTE *frame,
                                  ULONG length)
{
    struct p4wlan_unit *unit = client;
    ULONG packet_type;
    ULONG sequence;
    BOOL delivered = FALSE;

    if (!unit || !frame)
        return FALSE;

    if (length < P4WLAN_ETH_HEADER || length > P4WLAN_MAX_FRAME) {
        if (AttemptSemaphore(&unit->lock)) {
            ++unit->stats.BadData;
            __sync_fetch_and_add(&unit->rx_dropped_frames, 1);
            ReleaseSemaphore(&unit->lock);
        } else {
            __sync_fetch_and_add(&unit->rx_dropped_frames, 1);
        }
        return TRUE;
    }

    /* The owner dispatches outside the SDMMC lock. Wait for a concurrent
     * request update before looking for a matching read. */
    ObtainSemaphore(&unit->lock);
    if (!unit->hardware_ready || !unit->online || !unit->link_committed ||
        unit->callback_fault) {
        __sync_fetch_and_add(&unit->rx_dropped_frames, 1);
        ReleaseSemaphore(&unit->lock);
        return TRUE;
    }

    ++unit->stats.PacketsReceived;
    unit->rx_bytes += length;
    packet_type = ((ULONG)frame[12] << 8) | frame[13];
    sequence = unit->rx_sequence + 1;
    if (sequence == 0) {
        struct MinNode *node;
        sequence = 1;
        for (node = unit->openers.mlh_Head; node->mln_Succ;
             node = node->mln_Succ) {
            struct p4wlan_opener *opener =
                (struct p4wlan_opener *)((UBYTE *)node -
                    offsetof(struct p4wlan_opener, unit_node));
            opener->last_rx_frame = 0;
        }
    }
    unit->rx_sequence = sequence;
    ReleaseSemaphore(&unit->lock);

    for (;;) {
        struct p4wlan_opener *opener = NULL;
        struct p4wlan_request *item = NULL;
        struct MinNode *onode;
        const UBYTE *payload;
        ULONG payload_length, previous_length;
        BOOL raw;
        BOOL requeue = FALSE;
        BOOL is_broadcast = TRUE;
        ULONG i;

        ObtainSemaphore(&unit->lock);
        if (!unit->hardware_ready || !unit->online || !unit->link_committed ||
            unit->callback_fault) {
            ReleaseSemaphore(&unit->lock);
            return TRUE;
        }

        for (onode = unit->openers.mlh_Head; onode->mln_Succ;
             onode = onode->mln_Succ) {
            struct MinNode *rnode;
            struct p4wlan_opener *candidate_opener =
                (struct p4wlan_opener *)((UBYTE *)onode -
                    offsetof(struct p4wlan_opener, unit_node));
            if (candidate_opener->last_rx_frame == sequence)
                continue;
            for (rnode = candidate_opener->requests.mlh_Head;
                 rnode->mln_Succ; rnode = rnode->mln_Succ) {
                struct p4wlan_request *candidate =
                    (struct p4wlan_request *)((UBYTE *)rnode -
                        offsetof(struct p4wlan_request, owner_node));
                if (candidate->kind == P4WLAN_REQUEST_READ &&
                    candidate->state == P4WLAN_REQUEST_QUEUED &&
                    candidate->packet_type == packet_type) {
                    opener = candidate_opener;
                    item = candidate;
                    item->link_token = unit->selection_token;
                    break;
                }
            }
            if (item)
                break;
            /* An opener gets at most one matching read for this frame. */
            candidate_opener->last_rx_frame = sequence;
        }
        if (!item) {
            if (!delivered) {
                ++unit->rx_unmatched_frames;
                __sync_fetch_and_add(&unit->rx_dropped_frames, 1);
            }
            ReleaseSemaphore(&unit->lock);
            return TRUE;
        }
        opener->last_rx_frame = sequence;
        item->state = P4WLAN_REQUEST_ACTIVE;
        ReleaseSemaphore(&unit->lock);

        raw = (item->io_flags & SANA2IOF_RAW) != 0;
        payload = raw ? frame : frame + P4WLAN_ETH_HEADER;
        payload_length = raw ? length : length - P4WLAN_ETH_HEADER;
        for (i = 0; i < 6; ++i)
            if (frame[i] != 0xff)
                is_broadcast = FALSE;

        item->request->ios2_Req.io_Flags &=
            (UBYTE)~(SANA2IOF_BCAST | SANA2IOF_MCAST);
        if (is_broadcast)
            item->request->ios2_Req.io_Flags |= SANA2IOF_BCAST;
        else if (frame[0] & 1u)
            item->request->ios2_Req.io_Flags |= SANA2IOF_MCAST;
        p4wlan_zero_bytes(item->request->ios2_SrcAddr,
                          SANA2_MAX_ADDR_BYTES);
        p4wlan_zero_bytes(item->request->ios2_DstAddr,
                          SANA2_MAX_ADDR_BYTES);
        p4wlan_copy_bytes(item->request->ios2_SrcAddr, frame + 6, 6);
        p4wlan_copy_bytes(item->request->ios2_DstAddr, frame, 6);
        item->request->ios2_PacketType = packet_type;
        previous_length = item->request->ios2_DataLength;
        item->request->ios2_DataLength = payload_length;

        if (!raw && payload_length > P4WLAN_MTU) {
            item->completion_error = S2ERR_MTU_EXCEEDED;
            item->completion_wire = S2WERR_BUFF_ERROR;
            item->completion_sets_length = FALSE;
        } else if (opener->filter &&
                   !CALLHOOKPKT(opener->filter, item->request,
                                (APTR)payload)) {
            requeue = TRUE;
            item->request->ios2_DataLength = previous_length;
        } else {
            p4wlan_copy_fn copy = p4wlan_rx_copy(opener);
            if (!copy || !copy(item->data, (APTR)payload, payload_length)) {
                item->completion_error = S2ERR_NO_RESOURCES;
                item->completion_wire = S2WERR_BUFF_ERROR;
                item->completion_sets_length = FALSE;
            } else {
                item->completion_error = 0;
                item->completion_wire = 0;
                item->completion_length = payload_length;
                item->completion_sets_length = TRUE;
            }
        }

        ObtainSemaphore(&unit->lock);
        if (item->cancelled || opener->closing || !unit->online ||
            !unit->hardware_ready || !unit->link_committed ||
            item->link_token != unit->selection_token || unit->callback_fault) {
            item->completion_error = IOERR_ABORTED;
            item->completion_wire = S2WERR_GENERIC_ERROR;
            item->completion_sets_length = FALSE;
            requeue = FALSE;
        }
        if (requeue) {
            item->state = P4WLAN_REQUEST_QUEUED;
            ReleaseSemaphore(&unit->lock);
            continue;
        }
        item->state = P4WLAN_REQUEST_COMPLETING;
        if (item->completion_error == 0)
            delivered = TRUE;
        ReleaseSemaphore(&unit->lock);
        p4wlan_finish_request(unit, item);
    }
    return TRUE;
}

static BOOL p4wlan_send_one(struct p4wlan_unit *unit,
                            struct P4WifiBase *radio)
{
    struct p4wlan_request *item;
    struct p4wlan_opener *opener;
    struct MinList done;
    p4wlan_copy_fn copy;
    ULONG length;
    BOOL raw;
    BOOL copied;
    BOOL sent = FALSE;
    BOOL cancelled = FALSE;
    BYTE error;
    ULONG wire_error;

    /* Leave requests queued during a C6 throttle interval. The owner still
     * drains RX and control responses, including the resume interrupt. */
    if (p4wlan_has_work_hooks(radio) && radio->may_send && !radio->may_send(radio))
        return FALSE;
    if (!AttemptSemaphore(&unit->lock))
        return FALSE;
    NEWLIST(&done);
    if (!unit->online || !unit->hardware_ready || unit->callback_fault) {
        p4wlan_flush_all_locked(unit, &done, S2ERR_OUTOFSERVICE,
                                S2WERR_UNIT_OFFLINE, TRUE);
        ReleaseSemaphore(&unit->lock);
        p4wlan_finish_done(unit, &done);
        return FALSE;
    }
    {
        struct MinNode *node = unit->write_queue.mlh_Head;
        if (!node->mln_Succ) {
            ReleaseSemaphore(&unit->lock);
            return FALSE;
        }
        item = (struct p4wlan_request *)((UBYTE *)node -
            offsetof(struct p4wlan_request, write_node));
        REMOVE((struct Node *)&item->write_node);
    }
    item->state = P4WLAN_REQUEST_ACTIVE;
    opener = item->opener;
    copy = p4wlan_tx_copy(opener);
    raw = (item->io_flags & SANA2IOF_RAW) != 0;
    length = item->capacity;
    ReleaseSemaphore(&unit->lock);

    if (raw) {
        copied = copy && copy(unit->tx_frame, item->data, length);
    } else {
        p4wlan_copy_bytes(unit->tx_frame, item->destination, 6);
        p4wlan_copy_bytes(unit->tx_frame + 6, unit->mac, 6);
        unit->tx_frame[12] = (UBYTE)(item->packet_type >> 8);
        unit->tx_frame[13] = (UBYTE)item->packet_type;
        copied = copy && copy(unit->tx_frame + P4WLAN_ETH_HEADER,
                              item->data, length);
        length += P4WLAN_ETH_HEADER;
    }

    ObtainSemaphore(&unit->lock);
    cancelled = item->cancelled || opener->closing || !unit->online ||
        !unit->hardware_ready || !unit->link_committed || unit->callback_fault ||
        item->link_token != unit->selection_token;
    /* Linearize irreversible TX against AbortIO under the same lock. Once
     * committed, AbortIO must refuse rather than promise a suppressed frame.
     * Close/offline still cancel completion and drain the active reference. */
    if (copied && !cancelled)
        item->tx_committed = TRUE;
    ReleaseSemaphore(&unit->lock);

    if (copied && !cancelled) {
        if (radio && radio == unit->radio && radio->send_frame)
            sent = radio->send_frame(radio, unit->tx_frame, length);
        else
            sent = FALSE;
    }
    p4wlan_wipe_bytes(unit->tx_frame, sizeof(unit->tx_frame));

    if (!copied)
        error = S2ERR_NO_RESOURCES;
    else if (!sent)
        error = S2ERR_TX_FAILURE;
    else
        error = 0;
    wire_error = (error == S2ERR_NO_RESOURCES) ? S2WERR_BUFF_ERROR :
                 (error == 0) ? 0 : S2WERR_GENERIC_ERROR;

    ObtainSemaphore(&unit->lock);
    cancelled = item->cancelled || opener->closing;
    if (sent) {
        ++unit->stats.PacketsSent;
        unit->tx_bytes += length;
    } else if (!cancelled) {
        ++unit->tx_dropped_frames;
    }
    item->state = P4WLAN_REQUEST_COMPLETING;
    if (cancelled) {
        error = IOERR_ABORTED;
        wire_error = S2WERR_GENERIC_ERROR;
    }
    item->completion_error = error;
    item->completion_wire = wire_error;
    item->completion_sets_length = FALSE;
    ReleaseSemaphore(&unit->lock);
    p4wlan_finish_request(unit, item);
    return sent && !cancelled;
}

struct p4wlan_scan_public_record {
    struct TagItem tags[7];
    UBYTE ssid[33];
    UBYTE bssid[6];
    /* S2INFO_InfoElements: a UWORD byte count, then the IEs. */
    UWORD ies[1 + (P4WLAN_SCAN_IE_MAX + 1) / 2];
};

struct p4wlan_scan_publication {
    struct TagItem *lists[P4_HOSTED_SCAN_MAX_RECORDS];
    struct p4wlan_scan_public_record records[P4_HOSTED_SCAN_MAX_RECORDS];
};

/* Existing SANA SSID tags are C strings. Refuse an unrepresentable binary
 * SSID rather than publish a truncated identity. Hidden empty SSIDs survive. */
static BOOL p4wlan_scan_record_matches(const struct p4_hosted_scan_record *ap,
                                       const struct p4wlan_request *item)
{
    ULONG i;
    if (ap->ssid_size > 32 || ap->primary < 1 || ap->primary > 14)
        return FALSE;
    for (i = 0; i < ap->ssid_size; ++i) {
        if (!ap->ssid[i] ||
            (item->scan_filter_set && ap->ssid[i] != item->scan_filter[i]))
            return FALSE;
    }
    return !item->scan_filter_set || item->scan_filter[ap->ssid_size] == 0;
}

static BOOL p4wlan_scan_one(struct p4wlan_unit *unit, struct P4WifiBase *radio)
{
    struct p4wlan_request *item;
    struct p4wlan_scan_publication *publication = NULL;
    struct MinNode *node;
    ULONG count = 0, i;
    BOOL success, cancelled;

    if (!AttemptSemaphore(&unit->lock))
        return FALSE;
    node = unit->scan_queue.mlh_Head;
    if (!node->mln_Succ) {
        ReleaseSemaphore(&unit->lock);
        return FALSE;
    }
    item = (struct p4wlan_request *)((UBYTE *)node -
        offsetof(struct p4wlan_request, write_node));
    REMOVE((struct Node *)&item->write_node);
    item->state = P4WLAN_REQUEST_ACTIVE;
    success = unit->hardware_ready && !unit->callback_fault &&
              !item->opener->closing && !item->cancelled;
    ReleaseSemaphore(&unit->lock);

    p4wlan_zero_bytes((UBYTE *)&unit->scan_result, sizeof(unit->scan_result));
    success = success && radio == unit->radio && radio->scan &&
              radio->scan(radio, &unit->scan_result);
    if (success && (unit->scan_result.aps.status != 0 ||
                   unit->scan_result.aps.record_count >
                       P4_HOSTED_SCAN_MAX_RECORDS))
        success = FALSE;
    if (success) {
        publication = AllocPooled(item->data, sizeof(*publication));
        if (publication) {
            p4wlan_zero_bytes((UBYTE *)publication, sizeof(*publication));
            for (i = 0; i < unit->scan_result.aps.record_count; ++i) {
                const struct p4_hosted_scan_record *ap =
                    &unit->scan_result.aps.records[i];
                struct p4wlan_scan_public_record *record;
                BOOL privacy;
                if (!p4wlan_scan_record_matches(ap, item))
                    continue;
                record = &publication->records[count];
                p4wlan_copy_bytes(record->ssid, ap->ssid, ap->ssid_size);
                p4wlan_copy_bytes(record->bssid, ap->bssid, 6);
                record->ies[0] = (UWORD)p4wlan_scan_ies(ap,
                    (UBYTE *)&record->ies[1], &privacy);
#ifdef P4_WIFI_SCAN_DIAGNOSTICS
                /* Numeric scan metadata only: never SSID, BSSID or credentials. */
                bug("[WiFiAP] i=%lu a=%ld p=%ld g=%ld n=%lu\n",
                    (ULONG)i, (LONG)ap->authmode, (LONG)ap->pairwise_cipher,
                    (LONG)ap->group_cipher, (ULONG)record->ies[0]);
#endif
                record->tags[0].ti_Tag = S2INFO_SSID;
                record->tags[0].ti_Data = (IPTR)record->ssid;
                record->tags[1].ti_Tag = S2INFO_BSSID;
                record->tags[1].ti_Data = (IPTR)record->bssid;
                record->tags[2].ti_Tag = S2INFO_Channel;
                record->tags[2].ti_Data = ap->primary;
                record->tags[3].ti_Tag = S2INFO_Signal;
                record->tags[3].ti_Data = (IPTR)(LONG)ap->rssi;
                record->tags[4].ti_Tag = S2INFO_Capabilities;
                record->tags[4].ti_Data = privacy ? 0x0010u : 0;
                record->tags[5].ti_Tag = S2INFO_InfoElements;
                record->tags[5].ti_Data = (IPTR)record->ies;
                record->tags[6].ti_Tag = TAG_DONE;
                publication->lists[count++] = record->tags;
            }
        }
    }
    p4wlan_wipe_bytes((UBYTE *)&unit->scan_result, sizeof(unit->scan_result));

    ObtainSemaphore(&unit->lock);
    cancelled = item->cancelled || item->opener->closing ||
                !unit->hardware_ready || unit->callback_fault;
    item->state = P4WLAN_REQUEST_COMPLETING;
    item->completion_sets_length = FALSE;
    item->completion_error = cancelled ? IOERR_ABORTED :
        !success ? S2ERR_OUTOFSERVICE :
        !publication ? S2ERR_NO_RESOURCES : 0;
    item->completion_wire = item->completion_error ? S2WERR_GENERIC_ERROR : 0;
    if (item->completion_error == 0) {
        /* Atomic publication with respect to AbortIO/Close; the pool owns
         * the whole result until its caller deletes that pool after Reply. */
        item->request->ios2_StatData = publication->lists;
        item->completion_sets_length = TRUE;
        item->completion_length = count;
        publication = NULL;
    }
    ReleaseSemaphore(&unit->lock);
    if (publication)
        FreePooled(item->data, publication, sizeof(*publication));
    p4wlan_finish_request(unit, item);
    return TRUE;
}

static BOOL p4wlan_association_cancelled(APTR opaque)
{
    struct p4wlan_association *attempt = opaque;
    struct p4wlan_unit *unit = attempt->unit;
    BOOL cancelled;
    ObtainSemaphore(&unit->lock);
    cancelled = attempt->cancelled || attempt->opener->closing ||
        unit->active_association != attempt ||
        unit->selection_token != attempt->token || !unit->online ||
        !unit->hardware_ready || unit->callback_fault;
    ReleaseSemaphore(&unit->lock);
    return cancelled;
}

static BOOL p4wlan_confirmed_target_matches(
    const struct p4_wifi_link_info *info,
    const struct p4_wifi_association_target *target)
{
    ULONG i;
    if (info->ssid_length != target->ssid_length || !info->ssid_length ||
        info->ssid_length > 32 || !p4wlan_mac_valid(info->bssid) ||
        info->channel < 1 || info->channel > 14 ||
        (target->channel && info->channel != target->channel) ||
        (target->fullmac_profile ? info->authmode != target->authmode :
            !p4_wifi_legacy_bss_auth_ok(target->authmode,
                                        (long)info->authmode)) ||
        info->ssid[info->ssid_length])
        return FALSE;
    for (i = 0; i < info->ssid_length; ++i)
        if (info->ssid[i] != target->ssid[i]) return FALSE;
    return !target->bssid_set || p4wlan_mac_equal(info->bssid, target->bssid);
}

static BOOL p4wlan_associate_one(struct p4wlan_unit *unit,
                                 struct P4WifiBase *radio)
{
    struct p4wlan_association *attempt;
    struct p4_wifi_association_cancel cancel;
    struct MinList done;
    BOOL succeeded;
    NEWLIST(&done);
    if (!AttemptSemaphore(&unit->lock)) return TRUE;
    attempt = unit->pending_association;
    if (!attempt) {
        ReleaseSemaphore(&unit->lock);
        return FALSE;
    }
    if (!attempt->acknowledged) {
        ReleaseSemaphore(&unit->lock);
        return TRUE;
    }
    unit->pending_association = NULL;
    unit->active_association = attempt;
    ReleaseSemaphore(&unit->lock);
    cancel.context = attempt;
    cancel.cancelled = p4wlan_association_cancelled;
    succeeded = !p4wlan_association_cancelled(attempt) &&
        radio == unit->radio && radio->association_enabled && radio->associate &&
        radio->associate(radio, &attempt->target, &cancel);

    /* client_lock remains owned by this serialized service caller. No RPC
     * between associate's returned snapshot and this unit lifecycle fence. */
    ObtainSemaphore(&unit->lock);
    succeeded = succeeded && !attempt->cancelled && !attempt->opener->closing &&
        unit->active_association == attempt &&
        unit->selection_token == attempt->token && unit->online &&
        unit->hardware_ready && !unit->callback_fault &&
        p4wlan_confirmed_target_matches(&radio->confirmed_ap, &attempt->target);
    if (succeeded) {
        CopyMem(&radio->confirmed_ap, &unit->link_info, sizeof(unit->link_info));
        unit->link_opener = attempt->opener;
        ++attempt->opener->refs; /* committed link has its own lifecycle pin */
        unit->link_committed = TRUE;
        radio->associated = TRUE;
        /* The C6 reports the station connected only after the 4-way
         * handshake, so this is the moment the link carries data. */
        p4wlan_event_locked(unit, S2EVENT_CONNECT, &done);
    } else {
        /* An acknowledged attempt's late failure is not confirmed link loss.
         * Never synthesize CONNECT or DISCONNECT from a timeout/error;
         * WirelessManager times the attempt out and tries again. */
        radio->associated = FALSE;
    }
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    bug("[WiFiReq] t=%lu done=%lu\n", attempt->token, (ULONG)succeeded);
#endif
    unit->active_association = NULL;
    p4wlan_retire_association_locked(attempt);
    p4wlan_wipe_bytes((UBYTE *)&radio->confirmed_ap, sizeof(radio->confirmed_ap));
    ReleaseSemaphore(&unit->lock);
    p4wlan_finish_done(unit, &done);
    return TRUE;
}

/* Serialized owner service holds client_lock. Unit locks protect only local
 * metadata: neither close nor offline waits for RPC while holding that lock. */
static BOOL p4wlan_maintain_link(struct p4wlan_unit *unit,
                                 struct P4WifiBase *radio)
{
    struct MinList done;
    ULONG token;
    BOOL succeeded, notify;
    NEWLIST(&done);
    if (!AttemptSemaphore(&unit->lock)) return TRUE;
    if (unit->teardown_pending) {
        token = unit->selection_token;
        notify = unit->teardown_notify;
        radio->associated = FALSE;
        ReleaseSemaphore(&unit->lock);
        succeeded = radio == unit->radio && radio->disconnect &&
            radio->disconnect(radio);
        ObtainSemaphore(&unit->lock);
        if (!succeeded) {
            /* The old teardown failed, not an AP rejection. Ambiguous radio
             * state cannot be reused for a newer selection. */
            p4wlan_invalidate_selection_locked(unit);
            unit->teardown_pending = FALSE;
            unit->teardown_notify = FALSE;
            unit->callback_fault = TRUE;
            p4wlan_event_locked(unit, S2EVENT_ERROR, &done);
        } else if (unit->selection_token == token) {
            /* Close/cancel can revoke notification while RPC runs without
             * changing the selection token. Never fall back to broadcast. */
            notify = notify && unit->teardown_notify;
            unit->teardown_pending = FALSE;
            unit->teardown_notify = FALSE;
            if (notify)
                p4wlan_event_locked(unit, S2EVENT_DISCONNECT, &done);
        }
        ReleaseSemaphore(&unit->lock);
        p4wlan_finish_done(unit, &done);
        return TRUE;
    }
    if (unit->link_committed) {
        if (radio->link_state != P4_WIFI_LINK_UP &&
            radio->link_state != P4_WIFI_LINK_DOWN) {
            /* Preserve the accepted identity/pin until a correlated query
             * resolves the hint; the radio gate remains closed meanwhile. */
            radio->associated = FALSE;
            ReleaseSemaphore(&unit->lock);
            return TRUE;
        }
        if (radio->link_state == P4_WIFI_LINK_DOWN ||
            !p4_wifi_link_info_equal(&unit->link_info, &radio->observed_ap)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
            ULONG difference = 0, index;
            if (unit->link_info.ssid_length != radio->observed_ap.ssid_length)
                difference |= 1;
            if (unit->link_info.channel != radio->observed_ap.channel)
                difference |= 2;
            if (unit->link_info.authmode != radio->observed_ap.authmode)
                difference |= 4;
            if (!p4wlan_mac_equal(unit->link_info.bssid, radio->observed_ap.bssid))
                difference |= 8;
            for (index = 0; index < unit->link_info.ssid_length && index < 32; ++index)
                if (unit->link_info.ssid[index] != radio->observed_ap.ssid[index])
                    difference |= 16;
            bug("[WiFiRetire] k=%lu s=%lu d=%lu\n", 3UL,
                (ULONG)radio->link_state, difference);
#endif
            p4wlan_link_lost_locked(unit, &done);
            if (radio->link_state == P4_WIFI_LINK_DOWN)
                unit->teardown_pending = FALSE; /* absence already proved */
            radio->associated = FALSE;
        } else {
            radio->associated = TRUE; /* same accepted link, not a new CONNECT */
        }
    } else {
        radio->associated = FALSE;
    }
    ReleaseSemaphore(&unit->lock);
    p4wlan_finish_done(unit, &done);
    return FALSE;
}

struct p4wlan_network_publication {
    struct TagItem tags[5];
    struct p4_wifi_link_info info;
};

/* Caller pool owns the publication until it has consumed the reply. Never
 * publish pointers into a unit snapshot that a later selection can replace. */
static void p4wlan_network_info_locked(struct p4wlan_unit *unit,
                                       struct IOSana2Req *request)
{
    struct p4wlan_network_publication *publication;
    request->ios2_StatData = NULL;
    if (!unit->online || !unit->hardware_ready || !unit->link_committed ||
        unit->callback_fault) {
        request->ios2_Req.io_Error = S2ERR_OUTOFSERVICE;
        request->ios2_WireError = S2WERR_UNIT_OFFLINE;
        return;
    }
    if (!request->ios2_Data) {
        request->ios2_Req.io_Error = S2ERR_BAD_ARGUMENT;
        request->ios2_WireError = S2WERR_NULL_POINTER;
        return;
    }
    publication = AllocPooled(request->ios2_Data, sizeof(*publication));
    if (!publication) {
        request->ios2_Req.io_Error = S2ERR_NO_RESOURCES;
        request->ios2_WireError = S2WERR_GENERIC_ERROR;
        return;
    }
    p4wlan_zero_bytes((UBYTE *)publication, sizeof(*publication));
    CopyMem(&unit->link_info, &publication->info, sizeof(publication->info));
    publication->tags[0].ti_Tag = S2INFO_SSID;
    publication->tags[0].ti_Data = (IPTR)publication->info.ssid;
    publication->tags[1].ti_Tag = S2INFO_BSSID;
    publication->tags[1].ti_Data = (IPTR)publication->info.bssid;
    publication->tags[2].ti_Tag = S2INFO_Channel;
    publication->tags[2].ti_Data = publication->info.channel;
    publication->tags[3].ti_Tag = S2INFO_PortType;
    publication->tags[3].ti_Data = S2PORT_MANAGED;
    publication->tags[4].ti_Tag = TAG_DONE;
    request->ios2_StatData = publication->tags;
}

static void p4wlan_service_callback(APTR client, struct P4WifiBase *radio)
{
    struct p4wlan_unit *unit = client;
    unsigned sent;

    if (!unit || !radio)
        return;
    if (radio->link_state == P4_WIFI_LINK_CHECKING) {
        /* A periodic AP query already holds the RPC reservation. Service
         * only data for the committed selection until it finishes. */
        p4wlan_send_one(unit, radio);
        return;
    }
    if (p4wlan_maintain_link(unit, radio) ||
        p4wlan_associate_one(unit, radio) || p4wlan_scan_one(unit, radio))
        return;

    /* The owner polls RX after service returns. Give each frame its own
     * SDMMC acquisition and stop the burst as soon as TX stops progressing. */
    for (sent = 0; sent < P4WLAN_TX_BURST_LIMIT; ++sent)
        if (!p4wlan_send_one(unit, radio))
            break;
    if (sent == P4WLAN_TX_BURST_LIMIT && p4wlan_has_work_hooks(radio) &&
        radio->notify_work &&
        AttemptSemaphore(&unit->lock)) {
        if (unit->write_queue.mlh_Head->mln_Succ)
            radio->notify_work(radio, 0);
        ReleaseSemaphore(&unit->lock);
    }
}

static const struct p4_wifi_device_callbacks p4wlan_callbacks = {
    p4wlan_service_callback,
    p4wlan_frame_callback,
    p4wlan_ready_callback,
    p4wlan_stopped_callback
};

static void p4wlan_immediate_error(struct IOSana2Req *request,
                                   BYTE error, ULONG wire_error)
{
    request->ios2_Req.io_Error = error;
    request->ios2_WireError = wire_error;
}

static void p4wlan_device_query(struct p4wlan_unit *unit,
                                struct IOSana2Req *request)
{
    struct Sana2DeviceQuery *query =
        (struct Sana2DeviceQuery *)request->ios2_StatData;
    ULONG available;
    if (!query) {
        p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                               S2WERR_BAD_STATDATA);
        return;
    }
    available = query->SizeAvailable;
    if (available < 2 * sizeof(ULONG)) {
        p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                               S2WERR_BAD_STATDATA);
        return;
    }
    if (available > sizeof(*query))
        available = sizeof(*query);
    CopyMem(&unit->query, query, available);
    query->SizeSupplied = available;
}

static void p4wlan_newstyle_query(struct IOSana2Req *request)
{
    struct IOStdReq *std = (struct IOStdReq *)request;
    struct NSDeviceQueryResult *query =
        (struct NSDeviceQueryResult *)std->io_Data;
    if (!query || std->io_Length < sizeof(*query)) {
        p4wlan_immediate_error(request, IOERR_BADADDRESS,
                               S2WERR_BAD_STATDATA);
        return;
    }
    query->DevQueryFormat = 0;
    query->SizeAvailable = sizeof(*query);
    query->DeviceType = NSDEVTYPE_SANA2;
    query->DeviceSubType = 0;
    query->SupportedCommands = (UWORD *)p4wlan_supported_commands;
    std->io_Actual = sizeof(*query);
}

static BOOL p4wlan_validate_write(struct IOSana2Req *request,
                                 ULONG *length, BOOL *raw)
{
    *length = request->ios2_DataLength;
    *raw = (request->ios2_Req.io_Flags & SANA2IOF_RAW) != 0;
    if (!request->ios2_Data)
        return FALSE;
    if (*raw)
        return *length >= P4WLAN_ETH_HEADER &&
               *length <= P4WLAN_MAX_FRAME;
    return request->ios2_PacketType <= 0xffffu &&
           *length <= P4WLAN_MTU;
}

static BOOL p4wlan_scan_copy_filter(struct p4wlan_request *item,
                                    const struct TagItem *tags)
{
    ULONG visited = 0;
    BOOL ssid_seen = FALSE;
    if (!tags)
        return TRUE;
    while (tags && visited < P4WLAN_TAG_LIMIT) {
        ULONG tag = tags->ti_Tag;
        IPTR data = tags->ti_Data;
        ++tags;
        ++visited;
        if (tag == TAG_DONE)
            return TRUE;
        if (tag == TAG_IGNORE)
            continue;
        if (tag == TAG_MORE) {
            tags = (const struct TagItem *)data;
            if (!tags)
                return TRUE;
            continue;
        }
        if (tag == TAG_SKIP) {
            IPTR address = (IPTR)tags;
            if (data > (~(IPTR)0 - address) / sizeof(*tags) ||
                data > P4WLAN_TAG_LIMIT - visited)
                return FALSE;
            tags = (const struct TagItem *)(address + data * sizeof(*tags));
            visited += (ULONG)data;
            continue;
        }
        if (tag != S2INFO_SSID || ssid_seen)
            return FALSE;
        ssid_seen = TRUE;
        if (data) {
            const UBYTE *ssid = (const UBYTE *)data;
            ULONG length;
            for (length = 0; length <= 32; ++length) {
                item->scan_filter[length] = ssid[length];
                if (!ssid[length])
                    break;
            }
            if (length > 32)
                return FALSE;
            item->scan_filter_set = TRUE;
        }
    }
    return FALSE;
}

/* The commands that need the radio's MAC. AROSTCP sends them right after
 * OpenDevice, which can precede the owner's ready by a few milliseconds. */
static BOOL p4wlan_radio_starting_locked(struct p4wlan_unit *unit)
{
    return unit->attached && !unit->hardware_ready && !unit->radio_stopped &&
           !unit->callback_fault;
}

static void p4wlan_station_command_locked(struct p4wlan_unit *unit,
                                          struct IOSana2Req *request,
                                          ULONG command,
                                          struct MinList *done)
{
    switch (command) {
    case S2_GETSTATIONADDRESS:
        if (!unit->hardware_ready || unit->callback_fault) {
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
        } else {
            p4wlan_zero_bytes(request->ios2_SrcAddr,
                              SANA2_MAX_ADDR_BYTES);
            p4wlan_zero_bytes(request->ios2_DstAddr,
                              SANA2_MAX_ADDR_BYTES);
            p4wlan_copy_bytes(request->ios2_SrcAddr, unit->mac, 6);
            p4wlan_copy_bytes(request->ios2_DstAddr, unit->mac, 6);
        }
        break;

    case S2_CONFIGINTERFACE:
        if (!unit->hardware_ready || unit->callback_fault) {
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
        } else if (!p4wlan_mac_equal(request->ios2_SrcAddr, unit->mac)) {
            p4wlan_immediate_error(request, S2ERR_BAD_ADDRESS,
                                   S2WERR_SRC_ADDRESS);
        } else if (unit->configured) {
            /* A second SANA-II opener may attach after WirelessManager has
             * configured and brought this unit online. Report the existing
             * configuration, not an online-state failure: network stacks
             * use IS_CONFIGURED to attach without reconfiguring the unit.
             * Keep hardware and immutable-MAC validation above this path. */
            p4wlan_immediate_error(request, S2ERR_BAD_STATE,
                                   S2WERR_IS_CONFIGURED);
        } else if (unit->online) {
            p4wlan_immediate_error(request, S2ERR_BAD_STATE,
                                   S2WERR_UNIT_ONLINE);
        } else {
            p4wlan_configure_interface_locked(unit, done);
        }
        break;

    case S2_ONLINE:
        if (!unit->hardware_ready || unit->callback_fault) {
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
        } else if (!unit->configured) {
            p4wlan_immediate_error(request, S2ERR_BAD_STATE,
                                   S2WERR_NOT_CONFIGURED);
        } else {
            p4wlan_online_locked(unit, done);
        }
        break;

    }
}

/* Ready has just been published (or faulted): run or fail the parked
 * station commands in submission order, per opener. */
static void p4wlan_run_ready_waiters_locked(struct p4wlan_unit *unit,
                                            struct MinList *done)
{
    struct MinNode *onode;
    for (onode = unit->openers.mlh_Head; onode->mln_Succ;
         onode = onode->mln_Succ) {
        struct p4wlan_opener *opener =
            (struct p4wlan_opener *)((UBYTE *)onode -
                offsetof(struct p4wlan_opener, unit_node));
        struct MinNode *rnode;
        for (rnode = opener->requests.mlh_Head; rnode->mln_Succ;
             rnode = rnode->mln_Succ) {
            struct p4wlan_request *item =
                (struct p4wlan_request *)((UBYTE *)rnode -
                    offsetof(struct p4wlan_request, owner_node));
            struct IOSana2Req *request = item->request;
            if (item->kind != P4WLAN_REQUEST_READY ||
                item->state != P4WLAN_REQUEST_QUEUED)
                continue;
            request->ios2_Req.io_Error = 0;
            request->ios2_WireError = 0;
            p4wlan_station_command_locked(unit, request, item->command, done);
            p4wlan_add_done_locked(done, item, request->ios2_Req.io_Error,
                                   request->ios2_WireError);
        }
    }
}

static void p4wlan_begin_sana(struct p4wlan_unit *unit,
                              struct IOSana2Req *request)
{
    struct p4wlan_opener *opener;
    struct p4wlan_request *item = NULL;
    struct MinList done;
    ULONG command = request->ios2_Req.io_Command;
    ULONG event_mask = request->ios2_WireError;

    NEWLIST(&done);
    request->ios2_Req.io_Error = 0;
    request->ios2_WireError = 0;

    if (!unit || !unit->initialized) {
        p4wlan_immediate_error(request, IOERR_BADADDRESS,
                               S2WERR_GENERIC_ERROR);
        p4wlan_term_io(request);
        return;
    }
    if (command == S2_DEVICEQUERY) {
        p4wlan_device_query(unit, request);
        p4wlan_term_io(request);
        return;
    }
    if (command == NSCMD_DEVICEQUERY) {
        p4wlan_newstyle_query(request);
        p4wlan_term_io(request);
        return;
    }

#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
    bug("[WiFiIO] c=%lu p=%lu\n", command, 0UL);
#endif
    ObtainSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
    bug("[WiFiIO] c=%lu p=%lu\n", command, 1UL);
#endif
    opener = p4wlan_find_opener_locked(unit,
                                       request->ios2_BufferManagement);
    if (!opener) {
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
        p4wlan_finish_done(unit, &done);
        p4wlan_immediate_error(request, IOERR_BADADDRESS,
                               S2WERR_GENERIC_ERROR);
        p4wlan_term_io(request);
        return;
    }

#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
    bug("[WiFiIO] c=%lu p=%lu\n", command, 2UL);
#endif
    switch (command) {
    case S2_SETOPTIONS:
    {
        struct p4wlan_association *attempt;
        ULONG acknowledged_token;
        if (p4wlan_disassociate_options((const struct TagItem *)request->ios2_Data)) {
            if (!unit->online || !unit->hardware_ready || unit->callback_fault ||
                !unit->radio || !unit->radio->association_enabled) {
                BOOL had_teardown = unit->teardown_pending;
                /* Local leave remains usable after a radio fault. Revoke
                 * only this opener; do not introduce another physical RPC.
                 * Keep teardown already owed/in flight before this request. */
                p4wlan_cancel_opener_association_locked(unit, opener);
                unit->teardown_pending = had_teardown;
            } else {
                p4wlan_begin_teardown_locked(unit);
            }
            break;
        }
        if (!unit->online || !unit->hardware_ready || unit->callback_fault ||
            !unit->radio || !unit->radio->association_enabled) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
            bug("[WiFiReq] reject=1\n");
#endif
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
            break;
        }
        if (unit->selection_token == ~(ULONG)0) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        attempt = AllocVec(sizeof(*attempt), MEMF_PUBLIC | MEMF_CLEAR);
        if (!attempt) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        if (!p4wlan_copy_association_options(&attempt->target,
                (const struct TagItem *)request->ios2_Data)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
            bug("[WiFiReq] reject=2\n");
#endif
            p4wlan_wipe_bytes((UBYTE *)attempt, sizeof(*attempt));
            FreeVec(attempt);
            p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        p4wlan_replace_selection_locked(unit);
        attempt->unit = unit;
        attempt->opener = opener;
        attempt->token = unit->selection_token;
        ++opener->refs;
        unit->pending_association = attempt;
        acknowledged_token = attempt->token;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        bug("[WiFiReq] t=%lu ch=%lu a=%lu\n", attempt->token,
            (ULONG)attempt->target.channel, (ULONG)attempt->target.authmode);
#endif
        /* Force a message acknowledgment even for quick I/O. ReplyMsg may
         * invoke a PA_CALL hook, so never hold the unit lock across it. The
         * owner skips unacknowledged work; after Reply, identify it solely by
         * the non-reused selection token, not a possibly freed attempt/opener
         * or a request that the callback may already have reused. */
        request->ios2_Req.io_Flags &= (UBYTE)~IOF_QUICK;
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
        p4wlan_term_io(request);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 9UL);
#endif
        ObtainSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 10UL);
#endif
        if (unit->pending_association &&
            unit->pending_association->token == acknowledged_token)
            unit->pending_association->acknowledged = TRUE;
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 11UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 12UL);
#endif
        p4wlan_finish_done(unit, &done);
        return;
    }

    case S2_GETNETWORKINFO:
        p4wlan_network_info_locked(unit, request);
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        bug("[WiFiInfo] e=%ld v=%lu s=%lu\n",
            (LONG)request->ios2_Req.io_Error,
            (ULONG)(request->ios2_StatData != NULL),
            (ULONG)(unit->online ? 1u : 0u) |
                (unit->hardware_ready ? 2u : 0u) |
                (unit->link_committed ? 4u : 0u) |
                (unit->callback_fault ? 8u : 0u));
#endif
        break;

    case S2_GETWIRELESSCAPS:
    {
        ULONG *caps = request->ios2_StatData;
        if (!caps) {
            p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                                   S2WERR_BAD_STATDATA);
        } else {
            *caps = 0;
#if P4_WIFI_ASSOCIATION_RELEASED
            /* The C6 runs the WPA2 handshake, and SAE with required PMF
             * before it, and reports the station connected only after them;
             * it takes the PMK, or the SAE password, with S2_SETOPTIONS.
             * Released only with association itself (fullmac_policy.h). */
            *caps = S2WCAPF_4WAY_HANDSHAKE_STA_PSK | S2WCAPF_SAE_OFFLOAD_STA;
#endif
        }
        break;
    }

    case S2_GETNETWORKS:
        if (!unit->hardware_ready || unit->callback_fault) {
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
            break;
        }
        if (!request->ios2_Data) {
            p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                                   S2WERR_NULL_POINTER);
            break;
        }
        if (unit->scan_count ||
            unit->request_count >= P4WLAN_MAX_REQUESTS ||
            opener->request_count >= P4WLAN_MAX_REQUESTS) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 3UL);
#endif
        item = p4wlan_alloc_request(opener, request, P4WLAN_REQUEST_SCAN);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 4UL);
#endif
        if (!item) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        if (!p4wlan_scan_copy_filter(item, request->ios2_StatData)) {
            p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        item->data = request->ios2_Data; /* caller pool lives through Reply */
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 5UL);
#endif
        p4wlan_enqueue_locked(unit, opener, item);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 6UL);
#endif
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
        p4wlan_finish_done(unit, &done);
        return;

    case S2_GETSTATIONADDRESS:
    case S2_CONFIGINTERFACE:
    case S2_ONLINE:
        if (p4wlan_radio_starting_locked(unit)) {
            item = p4wlan_alloc_request(opener, request,
                                        P4WLAN_REQUEST_READY);
            if (!item) {
                p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                       S2WERR_GENERIC_ERROR);
                break;
            }
            if (opener->request_count >= P4WLAN_MAX_REQUESTS) {
                FreeVec(item);
                item = NULL;
                p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                       S2WERR_GENERIC_ERROR);
                break;
            }
            item->command = command;
            p4wlan_enqueue_locked(unit, opener, item);
            item = NULL;
            /* Ready runs the command, stopped, OFFLINE, AbortIO or Close
             * fails it. */
            ReleaseSemaphore(&unit->lock);
            p4wlan_finish_done(unit, &done);
            return;
        }
        p4wlan_station_command_locked(unit, request, command, &done);
        break;

    case S2_OFFLINE:
        p4wlan_set_offline_locked(unit, &done, FALSE);
        break;

    case S2_ONEVENT:
        if (p4wlan_onevent_immediate_locked(unit, opener, request, event_mask)) {
            break;
        }
        item = p4wlan_alloc_request(opener, request,
                                    P4WLAN_REQUEST_EVENT);
        if (!item) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        if (opener->request_count >= P4WLAN_MAX_REQUESTS ||
            opener->event_count >= P4WLAN_MAX_EVENTS ||
            unit->event_count >= P4WLAN_MAX_EVENTS) {
            FreeVec(item);
            item = NULL;
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        item->event_mask = event_mask;
        p4wlan_enqueue_locked(unit, opener, item);
        item = NULL;
        /* The queue owns this asynchronous request until an event or abort.
         * Replying in the common epilogue would let the caller re-submit an
         * outstanding request and spin forever re-arming S2_ONEVENT. */
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
        p4wlan_finish_done(unit, &done);
        return;

    case CMD_READ:
        /* WirelessManager parks EAPOL reads before association. Delivery,
         * not admission of these parked reads, requires a committed link. */
        if (!unit->online || !unit->hardware_ready || unit->callback_fault) {
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
            break;
        }
        /* DataLength is a CMD_READ result. CopyToBuff receives the actual
         * packet length and is responsible for handling the caller's buffer. */
        if (!request->ios2_Data || request->ios2_PacketType > 0xffffu) {
            p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                                   S2WERR_NULL_POINTER);
            break;
        }
        item = p4wlan_alloc_request(opener, request,
                                    P4WLAN_REQUEST_READ);
        if (!item) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        if (opener->request_count >= P4WLAN_MAX_REQUESTS ||
            opener->read_count >= P4WLAN_MAX_READS ||
            unit->read_count >= P4WLAN_MAX_READS) {
            FreeVec(item);
            item = NULL;
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        item->packet_type = request->ios2_PacketType;
        item->io_flags = request->ios2_Req.io_Flags;
        item->data = request->ios2_Data;
        p4wlan_enqueue_locked(unit, opener, item);
        item = NULL;
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
        p4wlan_finish_done(unit, &done);
        return;

    case CMD_WRITE:
    case S2_BROADCAST:
    case S2_MULTICAST:
    {
        ULONG length = 0;
        BOOL raw = FALSE;
        UBYTE destination[6];
        ULONG i;
        if (!unit->online || !unit->hardware_ready || !unit->link_committed ||
            unit->callback_fault) {
            p4wlan_immediate_error(request, S2ERR_OUTOFSERVICE,
                                   S2WERR_UNIT_OFFLINE);
            break;
        }
        if (!p4wlan_validate_write(request, &length, &raw)) {
            p4wlan_immediate_error(request,
                request->ios2_Data ? S2ERR_MTU_EXCEEDED : S2ERR_BAD_ARGUMENT,
                request->ios2_Data ? S2WERR_GENERIC_ERROR : S2WERR_NULL_POINTER);
            break;
        }
        if (command == S2_BROADCAST) {
            for (i = 0; i < 6; ++i)
                destination[i] = 0xff;
        } else {
            p4wlan_copy_bytes(destination, request->ios2_DstAddr, 6);
        }
        if (!raw && command == S2_MULTICAST &&
            (!(destination[0] & 1u) ||
             (destination[0] == 0xff && destination[1] == 0xff &&
              destination[2] == 0xff && destination[3] == 0xff &&
              destination[4] == 0xff && destination[5] == 0xff))) {
            p4wlan_immediate_error(request, S2ERR_BAD_ADDRESS,
                                   S2WERR_BAD_MULTICAST);
            break;
        }
        item = p4wlan_alloc_request(opener, request,
                                    P4WLAN_REQUEST_WRITE);
        if (!item) {
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        if (opener->request_count >= P4WLAN_MAX_REQUESTS ||
            opener->write_count >= P4WLAN_MAX_WRITES ||
            unit->write_count >= P4WLAN_MAX_WRITES) {
            FreeVec(item);
            item = NULL;
            p4wlan_immediate_error(request, S2ERR_NO_RESOURCES,
                                   S2WERR_GENERIC_ERROR);
            break;
        }
        item->capacity = length;
        item->link_token = unit->selection_token;
        item->packet_type = request->ios2_PacketType;
        item->io_flags = request->ios2_Req.io_Flags;
        item->data = request->ios2_Data;
        p4wlan_copy_bytes(item->destination, destination, 6);
        p4wlan_enqueue_locked(unit, opener, item);
        item = NULL;
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
        bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
        p4wlan_finish_done(unit, &done);
        return;
    }

    case CMD_FLUSH:
        p4wlan_flush_opener_locked(unit, opener, &done, IOERR_ABORTED,
                                   S2WERR_GENERIC_ERROR, TRUE);
        break;

    case S2_GETGLOBALSTATS:
        if (!request->ios2_StatData) {
            p4wlan_immediate_error(request, S2ERR_BAD_ARGUMENT,
                                   S2WERR_BAD_STATDATA);
        } else {
            CopyMem(&unit->stats, request->ios2_StatData,
                    sizeof(unit->stats));
        }
        break;

    default:
        p4wlan_immediate_error(request, S2ERR_NOT_SUPPORTED,
                               S2WERR_GENERIC_ERROR);
        break;
    }

#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
    bug("[WiFiIO] c=%lu p=%lu\n", command, 7UL);
#endif
    ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS
    bug("[WiFiIO] c=%lu p=%lu\n", command, 8UL);
#endif
    p4wlan_finish_done(unit, &done);
    if (item)
        FreeVec(item);
    p4wlan_term_io(request);
}

static BOOL GM_UNIQUENAME(Init)(LIBBASETYPEPTR LIBBASE)
{
    struct p4wlan_unit *unit = &LIBBASE->unit;
    SysBase = LIBBASE->sysbase;
    InitSemaphore(&unit->lock);
    NEWLIST(&unit->openers);
    NEWLIST(&unit->write_queue);
    NEWLIST(&unit->scan_queue);
    unit->pending_events = 0;
    unit->radio_stopped = FALSE;
    unit->query.SizeAvailable = sizeof(unit->query);
    unit->query.SizeSupplied = sizeof(unit->query);
    unit->query.DevQueryFormat = 0;
    unit->query.DeviceLevel = 0;
    unit->query.AddrFieldSize = 48;
    unit->query.MTU = P4WLAN_MTU;
    /* One-bit SDIO is the limiting link between the host and the radio.
     * AROSTCP interprets zero as a high-speed device and overprovisions reads. */
    unit->query.BPS = P4_WIFI_SDIO_CLOCK_HZ;
    unit->query.HardwareType = S2WireType_Ethernet;
    unit->initialized = TRUE;
    return TRUE;
}

/* One line per refused OpenDevice, so a stack that reports only "could not
 * be opened" can be matched to the step: 1/2/5 unit lock busy or unit
 * state, 3 radio resource missing, 4 radio refused attach (busy or no
 * owner), 6 radio stopped or faulted. */
static void p4wlan_open_refused(ULONG reason)
{
    bug("[WiFiOpen] refused reason=%lu\n", reason);
}

static BOOL GM_UNIQUENAME(Open)(LIBBASETYPEPTR LIBBASE,
                                struct IOSana2Req *request,
                                ULONG unit_number, ULONG flags)
{
    struct p4wlan_unit *unit = &LIBBASE->unit;
    struct p4wlan_opener *opener = NULL;
    struct P4WifiBase *radio = NULL;
    BOOL first_attach = FALSE;
    BOOL attached_ok = TRUE;
    APTR tag_list = NULL;

    if (!request || request->ios2_Req.io_Message.mn_Length <
                    sizeof(struct IOSana2Req)) {
        if (request)
            request->ios2_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }
    tag_list = request->ios2_BufferManagement;
    request->ios2_Req.io_Unit = NULL;
    request->ios2_BufferManagement = NULL;

    if (unit_number != 0 || (flags & SANA2OPF_PROM)) {
        request->ios2_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }
    opener = AllocVec(sizeof(*opener), MEMF_PUBLIC | MEMF_CLEAR);
    if (!opener) {
        request->ios2_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }
    if (!p4wlan_copy_open_tags(opener, (const struct TagItem *)tag_list)) {
        FreeVec(opener);
        request->ios2_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }
    NEWLIST(&opener->requests);
    opener->refs = 1;
    opener->exclusive = (flags & SANA2OPF_MINE) != 0;

    /* OpenDevice runs under Forbid.  AttemptSemaphore is deliberate: Open
     * never waits for another task or begins radio/transport work under it. */
    if (!AttemptSemaphore(&unit->lock)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        /* This is a sampled, non-atomic diagnostic, never admission state.
         * Do not dereference the owner task or print its address/name. The
         * registered resource and unit persist for this device lifetime. */
        struct Task *held_by = unit->lock.ss_Owner;
        LONG owner_role = !held_by ? 0 : held_by == FindTask(NULL) ? 1 :
            unit->radio && held_by == unit->radio->owner_task ? 2 : 3;
        LONG nest = unit->lock.ss_NestCount;
        LONG queued = unit->lock.ss_QueueCount;
        bug("[WiFiOpen] busy=1 owner=%ld nest=%ld queue=%ld\n",
            owner_role, nest, queued);
#endif
        FreeVec(opener);
        request->ios2_Req.io_Error = IOERR_UNITBUSY;
        p4wlan_open_refused(1);
        return FALSE;
    }
    if (!unit->initialized || unit->attaching ||
        unit->open_count >= P4WLAN_MAX_OPENERS ||
        (unit->exclusive_open || (opener->exclusive && unit->open_count))) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        ULONG reason = (!unit->initialized ? 1u : 0u) |
            (unit->attaching ? 2u : 0u) |
            (unit->open_count >= P4WLAN_MAX_OPENERS ? 4u : 0u) |
            (unit->exclusive_open ? 8u : 0u) |
            (opener->exclusive && unit->open_count ? 16u : 0u);
#endif
        ReleaseSemaphore(&unit->lock);
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        bug("[WiFiOpen] busy=2 reason=%lu\n", reason);
#endif
        FreeVec(opener);
        request->ios2_Req.io_Error = IOERR_UNITBUSY;
        p4wlan_open_refused(2);
        return FALSE;
    }
    if (!unit->attached) {
        unit->attaching = TRUE;
        unit->attached = TRUE; /* excludes concurrent first-open attempts */
        first_attach = TRUE;
    }
    radio = unit->radio;
    ReleaseSemaphore(&unit->lock);

    if (first_attach) {
        radio = (struct P4WifiBase *)OpenResource(
            (CONST_STRPTR)P4_WIFI_DEVICE_BRIDGE_NAME);
        if (!p4wlan_resource_valid(radio)) {
            attached_ok = FALSE;
        } else {
            unit->radio = radio;
            attached_ok = radio->attach(radio, unit, &p4wlan_callbacks);
        }
        if (!attached_ok) {
            /* A failed attach has no callback client; revert the provisional
             * state.  No client lock/detach or hardware action occurs here. */
            if (AttemptSemaphore(&unit->lock)) {
                unit->attached = FALSE;
                unit->attaching = FALSE;
                unit->radio = NULL;
                unit->hardware_ready = FALSE;
                p4wlan_zero_bytes(unit->mac, sizeof(unit->mac));
                ReleaseSemaphore(&unit->lock);
            } else {
                __sync_lock_test_and_set(&unit->attached, FALSE);
                __sync_lock_test_and_set(&unit->attaching, FALSE);
                unit->radio = NULL;
            }
            FreeVec(opener);
            request->ios2_Req.io_Error = IOERR_OPENFAIL;
            p4wlan_open_refused(radio ? 4 : 3);
            return FALSE;
        }
        __sync_lock_test_and_set(&unit->attaching, FALSE);
    }

    if (!AttemptSemaphore(&unit->lock)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        bug("[WiFiOpen] busy=3\n");
#endif
        FreeVec(opener);
        request->ios2_Req.io_Error = IOERR_UNITBUSY;
        p4wlan_open_refused(5);
        return FALSE;
    }
    /* A radio that is still starting admits the opener; station commands
     * wait for its ready. A stopped radio does not. */
    if (!unit->attached || unit->radio != radio || unit->callback_fault ||
        (unit->hardware_ready ? !p4wlan_mac_valid(unit->mac)
                              : unit->radio_stopped) ||
        unit->open_count >= P4WLAN_MAX_OPENERS || unit->attaching ||
        (unit->exclusive_open || (opener->exclusive && unit->open_count))) {
        ReleaseSemaphore(&unit->lock);
        FreeVec(opener);
        request->ios2_Req.io_Error = IOERR_OPENFAIL;
        p4wlan_open_refused(6);
        return FALSE;
    }
    ADDTAIL((struct List *)&unit->openers, (struct Node *)&opener->unit_node);
    ++unit->open_count;
    if (opener->exclusive)
        unit->exclusive_open = TRUE;
    request->ios2_Req.io_Unit = (struct Unit *)unit;
    request->ios2_BufferManagement = opener;
    request->ios2_Req.io_Error = 0;
    ReleaseSemaphore(&unit->lock);
    return TRUE;
}

static BOOL GM_UNIQUENAME(Close)(LIBBASETYPEPTR LIBBASE,
                                 struct IORequest *iorequest)
{
    struct p4wlan_unit *unit = &LIBBASE->unit;
    struct IOSana2Req *request = (struct IOSana2Req *)iorequest;
    struct p4wlan_opener *opener;
    struct MinList done;
    BYTE signal_bit = -1;
    ULONG signal_mask = 0;
    struct Task *task = FindTask(NULL);

    if (!request || request->ios2_Req.io_Message.mn_Length <
                    sizeof(struct IOSana2Req))
        return TRUE;
    opener = (struct p4wlan_opener *)request->ios2_BufferManagement;
    if (!opener)
        return TRUE;
    NEWLIST(&done);
    signal_bit = (BYTE)AllocSignal(-1);
    if (signal_bit >= 0)
        signal_mask = 1UL << signal_bit;
    else
        signal_mask = SIGF_SINGLE;

    ObtainSemaphore(&unit->lock);
    opener = p4wlan_find_opener_locked(unit, opener);
    if (!opener) {
        ReleaseSemaphore(&unit->lock);
        if (signal_bit >= 0)
            FreeSignal((ULONG)signal_bit);
        request->ios2_Req.io_Unit = NULL;
        request->ios2_BufferManagement = NULL;
        return TRUE;
    }
    opener->closing = TRUE;
    REMOVE((struct Node *)&opener->unit_node);
    if (unit->open_count)
        --unit->open_count;
    if (opener->exclusive)
        unit->exclusive_open = FALSE;
    p4wlan_flush_opener_locked(unit, opener, &done, IOERR_ABORTED,
                               S2WERR_GENERIC_ERROR, TRUE);
    opener->close_task = task;
    opener->close_signal = signal_mask;
    opener->close_waiter = TRUE;
    ReleaseSemaphore(&unit->lock);

    request->ios2_Req.io_Unit = NULL;
    request->ios2_BufferManagement = NULL;
    p4wlan_finish_done(unit, &done);

    for (;;) {
        BOOL complete;
        ObtainSemaphore(&unit->lock);
        complete = opener->refs <= 1;
        if (complete) {
            /* The one remaining reference is the Close-owned opener pin.
             * Clear the signal while the same lock excludes finalizers. */
            SetSignal(0, signal_mask);
            if (opener->refs == 1)
                opener->refs = 0;
            opener->close_waiter = FALSE;
            opener->close_task = NULL;
            opener->close_signal = 0;
            ReleaseSemaphore(&unit->lock);
            break;
        }

        /* Clear-and-test under the unit lock, then wait without it. The last
         * descriptor decrements and signals under this same lock, so it cannot
         * signal between the reference check and the clear. SIGF_SINGLE is
         * the documented Exec fallback when AllocSignal has no free bit. */
        SetSignal(0, signal_mask);
        ReleaseSemaphore(&unit->lock);
        Wait(signal_mask); /* Exec drops Forbid while this Close waits. */
    }

    if (signal_bit >= 0)
        FreeSignal((ULONG)signal_bit);
    FreeVec(opener);
    return TRUE;
}

static void p4wlan_begin(LIBBASETYPEPTR LIBBASE,
                         struct IOSana2Req *request)
{
    if (!request) return;
    request->ios2_Req.io_Error = 0;
    if (request->ios2_Req.io_Message.mn_Length < sizeof(*request)) {
        request->ios2_Req.io_Error = IOERR_BADLENGTH;
        p4wlan_term_io(request);
        return;
    }
    if (request->ios2_Req.io_Device != (struct Device *)LIBBASE ||
        request->ios2_Req.io_Unit != (struct Unit *)&LIBBASE->unit) {
        request->ios2_Req.io_Error = IOERR_BADADDRESS;
        p4wlan_term_io(request);
        return;
    }
    p4wlan_begin_sana(&LIBBASE->unit, request);
}

ADD2INITLIB(GM_UNIQUENAME(Init), 0)
ADD2OPENDEV(GM_UNIQUENAME(Open), 0)
ADD2CLOSEDEV(GM_UNIQUENAME(Close), 0)

AROS_LH1(void, begin_io,
         AROS_LHA(struct IORequest *, iorequest, A1),
         LIBBASETYPEPTR, LIBBASE, 5, esphosted)
{
    AROS_LIBFUNC_INIT
    p4wlan_begin(LIBBASE, (struct IOSana2Req *)iorequest);
    AROS_LIBFUNC_EXIT
}

AROS_LH1(LONG, abort_io,
         AROS_LHA(struct IORequest *, iorequest, A1),
         LIBBASETYPEPTR, LIBBASE, 6, esphosted)
{
    AROS_LIBFUNC_INIT
    struct IOSana2Req *request = (struct IOSana2Req *)iorequest;
    struct p4wlan_unit *unit = &LIBBASE->unit;
    struct p4wlan_opener *opener;
    struct p4wlan_request *item = NULL;
    BOOL complete = FALSE;
    struct MinList done;

    if (!request || request->ios2_Req.io_Message.mn_Length <
                    sizeof(struct IOSana2Req))
        return -1;
    if (request->ios2_Req.io_Device != (struct Device *)LIBBASE ||
        request->ios2_Req.io_Unit != (struct Unit *)unit ||
        !unit->initialized)
        return -1;

    NEWLIST(&done);
    ObtainSemaphore(&unit->lock);
    opener = p4wlan_find_opener_locked(unit,
                                       request->ios2_BufferManagement);
    if (opener) {
        struct MinNode *node;
        for (node = opener->requests.mlh_Head; node->mln_Succ;
             node = node->mln_Succ) {
            struct p4wlan_request *candidate =
                (struct p4wlan_request *)((UBYTE *)node -
                    offsetof(struct p4wlan_request, owner_node));
            if (candidate->request == request &&
                candidate->state != P4WLAN_REQUEST_COMPLETING) {
                item = candidate;
                break;
            }
        }
    }
    if (item) {
        if (item->kind == P4WLAN_REQUEST_WRITE && item->tx_committed) {
            ReleaseSemaphore(&unit->lock);
            return -1;
        }
        if (item->state == P4WLAN_REQUEST_QUEUED) {
            item->cancelled = TRUE;
            if (item->kind == P4WLAN_REQUEST_WRITE ||
                item->kind == P4WLAN_REQUEST_SCAN)
                REMOVE((struct Node *)&item->write_node);
            p4wlan_add_done_locked(&done, item,
                                   IOERR_ABORTED,
                                   S2WERR_GENERIC_ERROR);
            complete = TRUE;
        } else {
            item->cancelled = TRUE;
        }
    }
    ReleaseSemaphore(&unit->lock);

    if (complete) {
        /* The descriptor is already marked COMPLETING and cannot be claimed
         * by frame/service/Close.  Finish it through the regular ownership
         * release path. */
        p4wlan_finish_done(unit, &done);
        return 0;
    }
    return item ? 0 : -1;
    AROS_LIBFUNC_EXIT
}
