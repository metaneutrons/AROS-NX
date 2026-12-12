/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_OWNER_WAIT_H
#define P4_WIFI_OWNER_WAIT_H
#include <exec/ports.h>
#include <exec/tasks.h>
#include <devices/timer.h>

struct wifi_owner_waiter {
    struct MsgPort *port;
    struct timerequest *timer;
    LONG work_bit;
    ULONG work_mask;
};

/* The owner opens and closes this timer. A queue signal is level-latched
 * by Exec even if it arrives before Wait. A timer bounds missed wakeups. */
static BOOL wifi_waiter_open(struct wifi_owner_waiter *w)
{
    w->work_bit = AllocSignal(-1);
    if (w->work_bit < 0) return FALSE;
    w->work_mask = 1UL << w->work_bit;
    w->port = CreateMsgPort();
    if (w->port)
        w->timer = (struct timerequest *)CreateIORequest(w->port, sizeof(*w->timer));
    if (w->timer && !OpenDevice(TIMERNAME, UNIT_MICROHZ,
                               (struct IORequest *)w->timer, 0))
        return TRUE;
    if (w->timer) DeleteIORequest((struct IORequest *)w->timer);
    if (w->port) DeleteMsgPort(w->port);
    FreeSignal(w->work_bit);
    w->timer = NULL;
    w->work_mask = 0;
    return FALSE;
}

static ULONG wifi_waiter_sleep(struct wifi_owner_waiter *w, ULONG mask, ULONG usec)
{
    struct IORequest *io = (struct IORequest *)w->timer;
    ULONG timer_mask = 1UL << w->port->mp_SigBit;
    ULONG signals;
    SetSignal(0, timer_mask);
    w->timer->tr_node.io_Command = TR_ADDREQUEST;
    w->timer->tr_time.tv_secs = 0;
    w->timer->tr_time.tv_micro = usec;
    SendIO(io);
    signals = Wait(mask | timer_mask | SIGBREAKF_CTRL_C);
    if (!CheckIO(io)) AbortIO(io);
    WaitIO(io);
    if (signals & SIGBREAKF_CTRL_C)
        SetSignal(SIGBREAKF_CTRL_C, SIGBREAKF_CTRL_C);
    return signals;
}

static void wifi_waiter_close(struct wifi_owner_waiter *w)
{
    if (!w->timer) return;
    CloseDevice((struct IORequest *)w->timer);
    DeleteIORequest((struct IORequest *)w->timer);
    DeleteMsgPort(w->port);
    FreeSignal(w->work_bit);
    w->timer = NULL;
    w->work_mask = 0;
}
#endif
