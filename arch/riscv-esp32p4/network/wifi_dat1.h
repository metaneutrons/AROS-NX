/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_DAT1_H
#define P4_WIFI_DAT1_H

#include <exec/interrupts.h>
#include <exec/tasks.h>
#include <exec/types.h>

enum P4WifiDat1Error
{
    P4_WIFI_DAT1_ERROR_NONE = 0,
    P4_WIFI_DAT1_ERROR_BAD_ARGUMENT,
    P4_WIFI_DAT1_ERROR_WRONG_OWNER,
    P4_WIFI_DAT1_ERROR_BAD_CPU,
    P4_WIFI_DAT1_ERROR_GPIO_INTR3_ROUTE_BUSY,
    P4_WIFI_DAT1_ERROR_CLIC_LINE_BUSY,
    P4_WIFI_DAT1_ERROR_DAT1_GPIO_IRQ_BUSY,
    P4_WIFI_DAT1_ERROR_GPIO_INTR3_PIN_BUSY,
    P4_WIFI_DAT1_ERROR_DAT1_INPUT_DISABLED,
    P4_WIFI_DAT1_ERROR_DAT1_OUTPUT_UNSAFE,
    P4_WIFI_DAT1_ERROR_ROUTE_CHANGED,
    P4_WIFI_DAT1_ERROR_IRQ_REGISTRATION
};

/*
 * GPIO15 is SDIO slot1 DAT1 on the Guition board. This helper observes the
 * GPIO input while the SDIO bus is idle. The owner must disarm it before
 * every SDIO command/data phase that can use DAT1, then re-arm only after
 * the controller is idle again. This is necessary in both one-bit and
 * four-bit modes.
 *
 * Zero-initialize this object before the first open. Open/arm/disarm/take
 * must run on the same CPU as the owner task. Keep the owner and signal
 * allocated until close has returned.
 */
struct P4WifiDat1Wake
{
    struct Interrupt interrupt;
    struct Task *owner;
    ULONG signal_mask;
    volatile ULONG pending;
    volatile ULONG irq_count;
    ULONG route_address;
    ULONG route_before;
    ULONG saved_pin_type;
    ULONG cpu;
    ULONG error;
    ULONG error_detail;
    volatile BOOL opened;
    volatile BOOL armed;
};

/* Install the GPIO interrupt server, leaving DAT1 interrupt output disabled. */
BOOL p4_wifi_dat1_open(struct P4WifiDat1Wake *wake,
                       struct Task *owner, ULONG signal_mask);

/* Arm low-level DAT1 wake while the SDIO bus is idle. TRUE means armed. */
BOOL p4_wifi_dat1_arm(struct P4WifiDat1Wake *wake);

/* Disable DAT1 wake before any command or data transfer using DAT1. */
void p4_wifi_dat1_disarm(struct P4WifiDat1Wake *wake);

/* Non-consuming event/level check. Call only while the SDIO bus is idle. */
BOOL p4_wifi_dat1_pending(const struct P4WifiDat1Wake *wake);

/* Consume the event latch and report any still-active low DAT1 assertion. */
BOOL p4_wifi_dat1_take(struct P4WifiDat1Wake *wake);

/* Disarm, remove the Exec server, and restore only the GPIO bits we own. */
void p4_wifi_dat1_close(struct P4WifiDat1Wake *wake);

#endif /* P4_WIFI_DAT1_H */
