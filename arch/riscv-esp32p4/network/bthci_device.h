/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_BTHCI_DEVICE_H
#define P4_BTHCI_DEVICE_H

#include <exec/devices.h>
#include <exec/lists.h>
#include <exec/semaphores.h>
#include <exec/tasks.h>
#include <aros/libcall.h>
#include <aros/symbolsets.h>
#include <devices/bluetoothhci.h>

#include "runtime_probe.h"

/*
 * esphostedbthci.device: the HCI device in DEVS:Bluetooth for the ESP32-C6
 * next to the ESP32-P4. The C6 runs ESP-Hosted with its Bluetooth controller
 * on the hosted transport, so HCI packets travel over the same SDIO link as
 * Wi-Fi. esphosted.resource owns that link; this device is its second
 * client and only translates between the AROS HCI device protocol and the
 * resource's HCI hooks.
 *
 * Writes cannot go out from the caller's task: only the resource's owner task
 * may use the transport. BTCMD_WRITEHCI and BTCMD_WRITEACL are therefore
 * queued, the owner is woken, and the request is replied when the owner has
 * sent it from the service callback. Events and ACL data arrive in the owner
 * task and are copied into waiting read requests there.
 */

struct esphostedbthci_unit
{
    struct Unit unit;
    struct P4WifiBase *radio;
    /* Protects everything below. Taken by callers (BeginIO, AbortIO, Close)
     * and by the resource callbacks in the owner task; nothing waits for the
     * owner while holding it. */
    struct SignalSemaphore qlock;
    struct MinList events;
    struct MinList acl;
    struct MinList writes;
    struct MinList listeners;
    BOOL attached;
    BOOL ready;
    BOOL stopped;
    ULONG opens;
    struct Task *waiter;
    BYTE waiter_signal;
    ULONG dropped_events;
    ULONG dropped_acl;
};

struct esphostedbthci_listener
{
    struct MinNode node;
    struct MsgPort *port;
};

struct esphostedbthci_base
{
    struct Device device;
    struct ExecBase *sysbase;
    struct SignalSemaphore lock;
    struct esphostedbthci_unit *unit;
};

#endif
