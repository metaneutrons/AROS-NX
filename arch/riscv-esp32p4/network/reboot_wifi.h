/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_REBOOT_WIFI_H
#define P4_REBOOT_WIFI_H

#include <dos/dosextens.h>

#include "runtime_probe.h"

/* C:Reboot runs in task context. The reset interrupt itself cannot wait
 * for the SDIO owner to stop the station and acknowledge WiFiStop. */
static ULONG p4_wifi_prepare_reboot(struct P4WifiBase **radio_out)
{
    struct P4WifiBase *radio = OpenResource(P4_WIFI_DEVICE_BRIDGE_NAME);
    ULONG token = 0;
    unsigned tick;

    *radio_out = radio;
    if (!radio || radio->bridge_abi != P4_WIFI_DEVICE_BRIDGE_ABI ||
        radio->bridge_size < P4_WIFI_ABI12_PREFIX_SIZE || !radio->maintenance_request ||
        !radio->maintenance_poll || !radio->maintenance_release)
        return 0;

    /* Allow brief owner lock contention. A missing or unresponsive radio
     * must still allow a recovery reboot. Never release another task's lease. */
    for (tick = 0; tick < 50 && !token; ++tick) {
        token = radio->maintenance_request(radio);
        if (!token)
            Delay(1);
    }
    if (token) {
        /* The owner gives WiFiStop eight seconds. Leave time for dispatch. */
        for (tick = 0; tick < 500; ++tick) {
            ULONG state = radio->maintenance_poll(radio, token);
            if (state == P4_WIFI_MAINT_ACTIVE)
                return token;
            if (state != P4_WIFI_MAINT_REQUESTED && state != P4_WIFI_MAINT_BUSY)
                break;
            Delay(1);
        }
    }
    PutStr("Reboot: WLAN stop unconfirmed, rebooting\n");
    return token;
}

/* FAT can acknowledge Close before its delayed cache writeback. Flush the
 * boot and settings volumes from task context before requesting the reset. */
static void p4_flush_reboot_volumes(void)
{
    struct Process *process = (struct Process *)FindTask(NULL);
    APTR window = process->pr_WindowPtr;
    struct MsgPort *system, *settings;

    process->pr_WindowPtr = (APTR)-1;
    system = DeviceProc((CONST_STRPTR)"SYS:");
    settings = DeviceProc((CONST_STRPTR)"ENVARC:");
    if (system && !DoPkt(system, ACTION_FLUSH, 0, 0, 0, 0, 0))
        PrintFault(IoErr(), (CONST_STRPTR)"Reboot: SYS flush");
    if (settings && settings != system &&
        !DoPkt(settings, ACTION_FLUSH, 0, 0, 0, 0, 0))
        PrintFault(IoErr(), (CONST_STRPTR)"Reboot: ENVARC flush");
    process->pr_WindowPtr = window;
}

static void reboot_system(ULONG action)
{
    struct P4WifiBase *radio;
    ULONG token = p4_wifi_prepare_reboot(&radio);
    unsigned tick;

    p4_flush_reboot_volumes();
    ShutdownA(action);

    /* ShutdownA returned. Release our own lease so the station can restart. */
    for (tick = 0; token && tick < 50; ++tick) {
        if (radio->maintenance_release(radio, token))
            break;
        if (radio->maintenance_poll(radio, token) == P4_WIFI_MAINT_FAILED)
            break;
        Delay(1);
    }
}
#endif
