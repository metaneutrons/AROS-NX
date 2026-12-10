/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <aros/debug.h>
#include <exec/errors.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <utility/tagitem.h>

#include "bthci_device.h"
#include "device_bridge.h"
#include "hosted_hci.h"
#include "hosted_wire.h"

#include LC_LIBDEFS_FILE

/* Largest HCI packet body one hosted frame carries. */
#define BTHCI_BODY_MAX (P4_HOSTED_FRAME_MAX - P4_HOSTED_HEADER_SIZE)

static BOOL bthci_resource_valid(const struct P4WifiBase *radio)
{
    return radio && radio->bridge_abi == P4_WIFI_DEVICE_BRIDGE_ABI &&
           radio->bridge_size >= P4_WIFI_HCI_BRIDGE_SIZE &&
           radio->hci_attach && radio->hci_detach && radio->hci_send;
}

static void bthci_wake_waiter(struct esphostedbthci_unit *unit)
{
    if (unit->waiter)
        Signal(unit->waiter, 1UL << unit->waiter_signal);
}

/* Caller holds qlock. */
static void bthci_fail_list(struct MinList *list, BYTE error)
{
    struct IOBTHCIReq *ioreq;

    while ((ioreq = (struct IOBTHCIReq *)RemHead((struct List *)list))) {
        ioreq->iobt_Actual = 0;
        ioreq->iobt_Req.io_Error = error;
        ReplyMsg(&ioreq->iobt_Req.io_Message);
    }
}

/* Copy a packet without its H4 type byte into a waiting read request. */
static void bthci_complete_read(struct IOBTHCIReq *ioreq,
                                const UBYTE *packet, ULONG length)
{
    ULONG body = length - 1;

    if (body > ioreq->iobt_Length) {
        ioreq->iobt_Actual = ioreq->iobt_Length;
        ioreq->iobt_Req.io_Error = BTIOERR_OVERFLOW;
    } else {
        ioreq->iobt_Actual = body;
        ioreq->iobt_Req.io_Error = 0;
    }
    if (ioreq->iobt_Data && ioreq->iobt_Actual)
        CopyMem((APTR)(packet + 1), ioreq->iobt_Data, ioreq->iobt_Actual);
    ReplyMsg(&ioreq->iobt_Req.io_Message);
}

/* Owner task, under the resource's client_lock. */
static void bthci_cb_packet(APTR client, const UBYTE *packet, ULONG length)
{
    struct esphostedbthci_unit *unit = client;
    struct IOBTHCIReq *ioreq;
    struct MinNode *node;

    if (length < P4_HOSTED_HCI_PACKET_MIN)
        return;

    ObtainSemaphore(&unit->qlock);
    if (packet[0] == P4_HOSTED_H4_EVENT) {
        ioreq = (struct IOBTHCIReq *)RemHead((struct List *)&unit->events);
        if (ioreq)
            bthci_complete_read(ioreq, packet, length);
        else
            ++unit->dropped_events;

        /* Listeners watch events they did not ask for. One that cannot be
         * allocated for misses this event instead of stalling the owner. */
        for (node = unit->listeners.mlh_Head; node->mln_Succ;
             node = node->mln_Succ) {
            struct esphostedbthci_listener *listener =
                (struct esphostedbthci_listener *)node;
            struct BTHCIEventMsg *msg;
            ULONG body = length - 1;

            msg = AllocVec(sizeof(*msg), MEMF_PUBLIC | MEMF_CLEAR);
            if (!msg)
                continue;
            msg->bem_Msg.mn_Node.ln_Type = NT_MESSAGE;
            msg->bem_Msg.mn_Length = sizeof(*msg);
            CopyMem((APTR)(packet + 1), &msg->bem_Event,
                    body > sizeof(msg->bem_Event) ? sizeof(msg->bem_Event)
                                                  : body);
            PutMsg(listener->port, &msg->bem_Msg);
        }
    } else if (packet[0] == P4_HOSTED_H4_ACL) {
        ioreq = (struct IOBTHCIReq *)RemHead((struct List *)&unit->acl);
        if (ioreq)
            bthci_complete_read(ioreq, packet, length);
        else
            ++unit->dropped_acl;    /* nobody reading, as on USB */
    }
    ReleaseSemaphore(&unit->qlock);
}

/* Owner task, outside the transport lock: send what fits now, in order. */
static void bthci_cb_service(APTR client, struct P4WifiBase *radio)
{
    struct esphostedbthci_unit *unit = client;
    struct IOBTHCIReq *ioreq;
    UBYTE type;

    ObtainSemaphore(&unit->qlock);
    while ((ioreq = (struct IOBTHCIReq *)unit->writes.mlh_Head) &&
           ioreq->iobt_Req.io_Message.mn_Node.ln_Succ) {
        type = ioreq->iobt_Req.io_Command == BTCMD_WRITEACL ?
            P4_HOSTED_H4_ACL : P4_HOSTED_H4_COMMAND;
        if (!radio->hci_send(radio, type, ioreq->iobt_Data,
                             ioreq->iobt_Length))
            break;          /* transport busy; the next service retries */
        Remove((struct Node *)ioreq);
        ioreq->iobt_Actual = ioreq->iobt_Length;
        ioreq->iobt_Req.io_Error = 0;
        ReplyMsg(&ioreq->iobt_Req.io_Message);
    }
    ReleaseSemaphore(&unit->qlock);
}

static void bthci_cb_ready(APTR client)
{
    struct esphostedbthci_unit *unit = client;

    ObtainSemaphore(&unit->qlock);
    unit->ready = TRUE;
    unit->stopped = FALSE;
    bthci_wake_waiter(unit);
    ReleaseSemaphore(&unit->qlock);
}

/* The C6 went away; its controller state with it. Writes cannot complete.
 * Reads stay queued for the controller that comes back. */
static void bthci_cb_stopped(APTR client)
{
    struct esphostedbthci_unit *unit = client;

    ObtainSemaphore(&unit->qlock);
    unit->ready = FALSE;
    unit->stopped = TRUE;
    bthci_fail_list(&unit->writes, BTIOERR_BTOFFLINE);
    bthci_wake_waiter(unit);
    ReleaseSemaphore(&unit->qlock);
}

static const struct p4_hci_callbacks bthci_callbacks = {
    bthci_cb_service,
    bthci_cb_packet,
    bthci_cb_ready,
    bthci_cb_stopped
};

static int GM_UNIQUENAME(Init)(LIBBASETYPEPTR base)
{
    InitSemaphore(&base->lock);
    base->unit = NULL;
    return TRUE;
}

/*
 * One unit for the one controller. It is created and attached on the first
 * open and kept: the resource's callbacks may run at any time, so the unit
 * must outlive every close. Close only drops the caller's requests.
 */
static struct esphostedbthci_unit *bthci_unit_get(LIBBASETYPEPTR base)
{
    struct esphostedbthci_unit *unit = base->unit;

    if (unit)
        return unit;
    unit = AllocVec(sizeof(*unit), MEMF_PUBLIC | MEMF_CLEAR);
    if (!unit)
        return NULL;
    NEWLIST(&unit->unit.unit_MsgPort.mp_MsgList);
    NEWLIST((struct List *)&unit->events);
    NEWLIST((struct List *)&unit->acl);
    NEWLIST((struct List *)&unit->writes);
    NEWLIST((struct List *)&unit->listeners);
    InitSemaphore(&unit->qlock);
    base->unit = unit;
    return unit;
}

/* Wait until the C6 transport is up, or the radio has ended. The resource
 * promises one of ready or stopped for an attached client. */
static BOOL bthci_wait_ready(struct esphostedbthci_unit *unit)
{
    BYTE signal = AllocSignal(-1);
    BOOL ready;

    if (signal == -1)
        return FALSE;
    ObtainSemaphore(&unit->qlock);
    unit->waiter_signal = signal;
    unit->waiter = FindTask(NULL);
    while (!unit->ready && !unit->stopped) {
        ReleaseSemaphore(&unit->qlock);
        Wait(1UL << signal);
        ObtainSemaphore(&unit->qlock);
    }
    ready = unit->ready;
    unit->waiter = NULL;
    ReleaseSemaphore(&unit->qlock);
    FreeSignal(signal);
    return ready;
}

static int GM_UNIQUENAME(Open)(LIBBASETYPEPTR base, struct IOBTHCIReq *ioreq,
                               ULONG unitnum, ULONG flags)
{
    struct esphostedbthci_unit *unit;
    BOOL ok = FALSE;

    (void)flags;
    ioreq->iobt_Req.io_Unit = NULL;
    if (ioreq->iobt_Req.io_Message.mn_Length < sizeof(struct IOBTHCIReq)) {
        ioreq->iobt_Req.io_Error = IOERR_BADLENGTH;
        return FALSE;
    }
    if (unitnum != 0) {
        ioreq->iobt_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }

    ObtainSemaphore(&base->lock);
    unit = bthci_unit_get(base);
    if (unit && !unit->attached) {
        struct P4WifiBase *radio = (struct P4WifiBase *)OpenResource(
            (CONST_STRPTR)P4_WIFI_DEVICE_BRIDGE_NAME);

        if (bthci_resource_valid(radio)) {
            unit->radio = radio;
            unit->stopped = FALSE;
            unit->attached = radio->hci_attach(radio, unit, &bthci_callbacks);
        }
        if (!unit->attached)
            bug("[BTHCI] esphosted.resource has no HCI client slot\n");
    }
    if (unit && unit->attached) {
        ok = bthci_wait_ready(unit);
        if (ok)
            ++unit->opens;
    }
    ReleaseSemaphore(&base->lock);

    if (!ok) {
        ioreq->iobt_Req.io_Error = IOERR_OPENFAIL;
        return FALSE;
    }
    ioreq->iobt_Req.io_Unit = (struct Unit *)unit;
    ioreq->iobt_Req.io_Error = 0;
    return TRUE;
}

static int GM_UNIQUENAME(Close)(LIBBASETYPEPTR base, struct IOBTHCIReq *ioreq)
{
    struct esphostedbthci_unit *unit =
        (struct esphostedbthci_unit *)ioreq->iobt_Req.io_Unit;
    struct esphostedbthci_listener *listener;

    if (unit) {
        ObtainSemaphore(&base->lock);
        if (unit->opens && --unit->opens == 0) {
            ObtainSemaphore(&unit->qlock);
            bthci_fail_list(&unit->events, IOERR_ABORTED);
            bthci_fail_list(&unit->acl, IOERR_ABORTED);
            bthci_fail_list(&unit->writes, IOERR_ABORTED);
            while ((listener = (struct esphostedbthci_listener *)
                        RemHead((struct List *)&unit->listeners)))
                FreeVec(listener);
            ReleaseSemaphore(&unit->qlock);
        }
        ReleaseSemaphore(&base->lock);
    }
    ioreq->iobt_Req.io_Unit = (APTR)-1;
    ioreq->iobt_Req.io_Device = (APTR)-1;
    return TRUE;
}

ADD2INITLIB(GM_UNIQUENAME(Init), 0)
ADD2OPENDEV(GM_UNIQUENAME(Open), 0)
ADD2CLOSEDEV(GM_UNIQUENAME(Close), 0)

static void bthci_query(struct IOBTHCIReq *ioreq)
{
    struct TagItem *tag = (struct TagItem *)ioreq->iobt_Data;

    /* Walked by hand: utility.library is not a dependency of this device. */
    for (; tag && tag->ti_Tag != TAG_DONE; ++tag) {
        if (tag->ti_Tag == TAG_MORE) {
            tag = (struct TagItem *)tag->ti_Data;
            if (!tag)
                break;
            --tag;
            continue;
        }
        if (tag->ti_Tag == TAG_SKIP) {
            tag += tag->ti_Data;
            continue;
        }
        switch (tag->ti_Tag) {
        case BTA_Author:
            *((STRPTR *)tag->ti_Data) = "The AROS Development Team";
            break;
        case BTA_ProductName:
            *((STRPTR *)tag->ti_Data) = "ESP32-C6 Bluetooth LE";
            break;
        case BTA_Description:
            *((STRPTR *)tag->ti_Data) =
                "HCI over ESP-Hosted SDIO to the ESP32-C6";
            break;
        case BTA_Copyright:
            *((STRPTR *)tag->ti_Data) = "(C) 2026 The AROS Development Team";
            break;
        case BTA_Version:
            *((ULONG *)tag->ti_Data) = 1;
            break;
        case BTA_Revision:
            *((ULONG *)tag->ti_Data) = 0;
            break;
        case BTA_DriverVersion:
            *((ULONG *)tag->ti_Data) = 1;
            break;
        }
    }
    ioreq->iobt_Req.io_Error = 0;
}

/* Returns 0 when the request is done, -1 when it was queued. */
static LONG bthci_request(struct esphostedbthci_unit *unit,
                          struct IOBTHCIReq *ioreq)
{
    struct esphostedbthci_listener *listener;
    struct MinNode *node;
    struct MinList *queue;

    switch (ioreq->iobt_Req.io_Command) {
    case BTCMD_QUERYDEVICE:
        bthci_query(ioreq);
        return 0;

    case BTCMD_WRITEHCI:
    case BTCMD_WRITEACL:
        ioreq->iobt_Actual = 0;
        if (!ioreq->iobt_Data || ioreq->iobt_Length == 0 ||
            ioreq->iobt_Length > BTHCI_BODY_MAX) {
            ioreq->iobt_Req.io_Error = BTIOERR_BADPARAMS;
            return 0;
        }
        ObtainSemaphore(&unit->qlock);
        if (!unit->ready) {
            ReleaseSemaphore(&unit->qlock);
            ioreq->iobt_Req.io_Error = BTIOERR_BTOFFLINE;
            return 0;
        }
        AddTail((struct List *)&unit->writes,
                (struct Node *)&ioreq->iobt_Req.io_Message.mn_Node);
        ReleaseSemaphore(&unit->qlock);
        if (unit->radio->notify_work)
            unit->radio->notify_work(unit->radio, ioreq->iobt_Length);
        return -1;

    case BTCMD_READEVENT:
    case BTCMD_READACL:
        queue = ioreq->iobt_Req.io_Command == BTCMD_READEVENT ?
            &unit->events : &unit->acl;
        ObtainSemaphore(&unit->qlock);
        AddTail((struct List *)queue,
                (struct Node *)&ioreq->iobt_Req.io_Message.mn_Node);
        ReleaseSemaphore(&unit->qlock);
        return -1;

    case BTCMD_ADDMSGPORT:
        listener = AllocVec(sizeof(*listener), MEMF_PUBLIC | MEMF_CLEAR);
        if (!listener) {
            ioreq->iobt_Req.io_Error = BTIOERR_OUTOFMEMORY;
            return 0;
        }
        listener->port = (struct MsgPort *)ioreq->iobt_Data;
        ObtainSemaphore(&unit->qlock);
        AddTail((struct List *)&unit->listeners, (struct Node *)listener);
        ReleaseSemaphore(&unit->qlock);
        ioreq->iobt_Req.io_Error = 0;
        return 0;

    case BTCMD_REMMSGPORT:
        ObtainSemaphore(&unit->qlock);
        for (node = unit->listeners.mlh_Head; node->mln_Succ;
             node = node->mln_Succ) {
            listener = (struct esphostedbthci_listener *)node;
            if (listener->port == (struct MsgPort *)ioreq->iobt_Data) {
                Remove((struct Node *)node);
                FreeVec(listener);
                break;
            }
        }
        ReleaseSemaphore(&unit->qlock);
        ioreq->iobt_Req.io_Error = 0;
        return 0;

    /* The C6 controller is LE only: no SCO. */
    case BTCMD_SETUPSCO:
    case BTCMD_READSCO:
    case BTCMD_WRITESCO:
    default:
        ioreq->iobt_Req.io_Error = IOERR_NOCMD;
        return 0;
    }
}

AROS_LH1(void, begin_io,
         AROS_LHA(struct IOBTHCIReq *, ioreq, A1),
         LIBBASETYPEPTR, base, 5, Esp32p4bthci)
{
    AROS_LIBFUNC_INIT

    struct esphostedbthci_unit *unit =
        (struct esphostedbthci_unit *)ioreq->iobt_Req.io_Unit;
    LONG ret = 0;

    (void)base;
    ioreq->iobt_Req.io_Message.mn_Node.ln_Type = NT_MESSAGE;
    ioreq->iobt_Req.io_Error = 0;
    if (!unit || unit == (APTR)-1 || !unit->attached)
        ioreq->iobt_Req.io_Error = IOERR_OPENFAIL;
    else
        ret = bthci_request(unit, ioreq);

    if (ret >= 0) {
        if (!(ioreq->iobt_Req.io_Flags & IOF_QUICK))
            ReplyMsg(&ioreq->iobt_Req.io_Message);
    } else {
        ioreq->iobt_Req.io_Flags &= ~IOF_QUICK;
    }

    AROS_LIBFUNC_EXIT
}

AROS_LH1(LONG, abort_io,
         AROS_LHA(struct IOBTHCIReq *, ioreq, A1),
         LIBBASETYPEPTR, base, 6, Esp32p4bthci)
{
    AROS_LIBFUNC_INIT

    struct esphostedbthci_unit *unit =
        (struct esphostedbthci_unit *)ioreq->iobt_Req.io_Unit;
    struct MinList *lists[3];
    struct MinNode *node;
    LONG found = -1;
    int i;

    (void)base;
    if (!unit || unit == (APTR)-1)
        return -1;
    lists[0] = &unit->events;
    lists[1] = &unit->acl;
    lists[2] = &unit->writes;

    /* qlock also excludes the owner's service callback, so a write is
     * either still queued here or already sent and replied. */
    ObtainSemaphore(&unit->qlock);
    for (i = 0; i < 3 && found; ++i) {
        for (node = lists[i]->mlh_Head; node->mln_Succ;
             node = node->mln_Succ) {
            if ((APTR)node == (APTR)ioreq) {
                Remove((struct Node *)node);
                found = 0;
                break;
            }
        }
    }
    if (!found) {
        ioreq->iobt_Actual = 0;
        ioreq->iobt_Req.io_Error = IOERR_ABORTED;
        ReplyMsg(&ioreq->iobt_Req.io_Message);
    }
    ReleaseSemaphore(&unit->qlock);
    return found;

    AROS_LIBFUNC_EXIT
}
