/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */

#include "../board/board.h"
#include "wifi_dat1.h"
#ifndef P4_BOARD_WIFI_SLOT
#define P4_BOARD_WIFI_SLOT 0
#endif
#ifndef P4_BOARD_WIFI_D1_GPIO
#define P4_BOARD_WIFI_D1_GPIO -1
#endif
#if defined(P4_WIFI_HOSTED_OWNER) && P4_WIFI_HOSTED_OWNER && \
    defined(P4_BOARD_JC1060P470C) && P4_BOARD_JC1060P470C && \
    defined(P4_JC1060_PANEL_V2) && P4_JC1060_PANEL_V2 && \
    P4_BOARD_WIFI_SDIO && P4_BOARD_WIFI_SLOT == 1 && \
    P4_BOARD_WIFI_D1_GPIO == 15
#include <aros/debug.h>
#include <exec/interrupts.h>
#include <hardware/intbits.h>
#include <proto/exec.h>
#include <proto/kernel.h>

#include "../kernel/hardware.h"
#include "wifi_dat1_logic.h"

#define WIFI_DAT1_GPIO_BASE          P4_GPIO_BASE
#define WIFI_DAT1_PIN_REG(pin)       (0x0074UL + (pin) * 4UL)
#define WIFI_DAT1_GPIO_IN            0x003CUL
#define WIFI_DAT1_GPIO_STATUS        0x0044UL
#define WIFI_DAT1_GPIO_STATUS_W1TC   0x004CUL
#define WIFI_DAT1_GPIO_ENABLE        0x0020UL
#define WIFI_DAT1_PIN_INT_TYPE_S     7
#define WIFI_DAT1_PIN_INT_TYPE_M     (7UL << WIFI_DAT1_PIN_INT_TYPE_S)
#define WIFI_DAT1_PIN_INT_LOW_LEVEL  4UL
#define WIFI_DAT1_PIN_INT_ENA_S      13
#define WIFI_DAT1_PIN_INT_ENA_M      (0x1FUL << WIFI_DAT1_PIN_INT_ENA_S)
#define WIFI_DAT1_PIN_INT3_ENA       (1UL << (WIFI_DAT1_PIN_INT_ENA_S + 4))
#define WIFI_DAT1_GPIO_INTR3_SOURCE  77UL
#define WIFI_DAT1_CLIC_LINE          24UL
#define WIFI_DAT1_INTMTX_SOURCES     128UL
#define WIFI_DAT1_INTMTX_BASE        (P4_HPPERIPH1_BASE + 0x16000UL)
#define WIFI_DAT1_INTMTX_CORE_STRIDE 0x800UL
#define WIFI_DAT1_INTMTX_MAP(cpu, source) \
    (WIFI_DAT1_INTMTX_BASE + (cpu) * WIFI_DAT1_INTMTX_CORE_STRIDE + \
     (source) * 4UL)

#define WIFI_DAT1_MMIO(address) \
    (*(volatile ULONG *)(IPTR)(address))

static ULONG wifi_dat1_read(ULONG offset)
{
    return WIFI_DAT1_MMIO(WIFI_DAT1_GPIO_BASE + offset);
}

static void wifi_dat1_write(ULONG offset, ULONG value)
{
    WIFI_DAT1_MMIO(WIFI_DAT1_GPIO_BASE + offset) = value;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

static const char *wifi_dat1_error_text(ULONG error)
{
    switch (error)
    {
        case P4_WIFI_DAT1_ERROR_BAD_ARGUMENT:
            return "invalid owner or signal mask";
        case P4_WIFI_DAT1_ERROR_WRONG_OWNER:
            return "open must run in the owner task";
        case P4_WIFI_DAT1_ERROR_BAD_CPU:
            return "unsupported CPU number";
        case P4_WIFI_DAT1_ERROR_GPIO_INTR3_ROUTE_BUSY:
            return "GPIO_INTR3 matrix route is already occupied";
        case P4_WIFI_DAT1_ERROR_CLIC_LINE_BUSY:
            return "CLIC line 24 already has a matrix source";
        case P4_WIFI_DAT1_ERROR_DAT1_GPIO_IRQ_BUSY:
            return "GPIO15 already has an interrupt client";
        case P4_WIFI_DAT1_ERROR_GPIO_INTR3_PIN_BUSY:
            return "another GPIO already uses GPIO_INTR3";
        case P4_WIFI_DAT1_ERROR_DAT1_INPUT_DISABLED:
            return "GPIO15 input is disabled";
        case P4_WIFI_DAT1_ERROR_DAT1_OUTPUT_UNSAFE:
            return "GPIO15 output is not normal SDMMC D1 with peripheral OEN";
        case P4_WIFI_DAT1_ERROR_ROUTE_CHANGED:
            return "DAT1 interrupt route changed after open";
        case P4_WIFI_DAT1_ERROR_IRQ_REGISTRATION:
            return "Exec could not register CLIC line 24";
        default:
            return "unknown DAT1 wake error";
    }
}

static BOOL wifi_dat1_fail(struct P4WifiDat1Wake *wake,
                           ULONG error, ULONG detail)
{
    if (wake)
    {
        wake->error = error;
        wake->error_detail = detail;
    }
#if (defined(P4_WIFI_IO_DIAGNOSTICS) && P4_WIFI_IO_DIAGNOSTICS) || \
    (defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS)
    bug("[WiFi] DAT1 wake unavailable: %s detail=%08lx\n",
        wifi_dat1_error_text(error), detail);
#else
    (void)wifi_dat1_error_text;
#endif
    return FALSE;
}

static ULONG wifi_dat1_pin_read(void)
{
    return wifi_dat1_read(WIFI_DAT1_PIN_REG(P4_WIFI_DAT1_GPIO_NUM));
}

/* Only called while local interrupts are masked or from the IRQ handler. */
static void wifi_dat1_set_output3(BOOL enabled)
{
    ULONG value = wifi_dat1_pin_read();

    if (enabled)
        value |= WIFI_DAT1_PIN_INT3_ENA;
    else
        value &= ~WIFI_DAT1_PIN_INT3_ENA;
    wifi_dat1_write(WIFI_DAT1_PIN_REG(P4_WIFI_DAT1_GPIO_NUM), value);
}

/*
 * GPIO_INTR3 is a shared bank output. The open-time scan reserves it for
 * DAT1; the handler still filters the shared status bank and acknowledges
 * only GPIO15, so unrelated pending bits are left for their own handlers.
 */
AROS_INTH1(P4WifiDat1Interrupt, struct P4WifiDat1Wake *, wake)
{
    ULONG status;
    ULONG pin;

    AROS_INTFUNC_INIT

    if (!wake || !wake->opened || !wake->armed)
        return FALSE;

    status = wifi_dat1_read(WIFI_DAT1_GPIO_STATUS);
    if (!p4_wifi_dat1_status_is_ours(status))
        return FALSE;

    pin = wifi_dat1_pin_read();
    if (!(pin & WIFI_DAT1_PIN_INT3_ENA))
        return FALSE;

    /* Stop the level source before clearing its status or signaling Exec. */
    wifi_dat1_set_output3(FALSE);
    wake->armed = FALSE;
    wifi_dat1_write(WIFI_DAT1_GPIO_STATUS_W1TC,
                    p4_wifi_dat1_status_ack_mask(status));

    __atomic_add_fetch(&wake->irq_count, 1UL, __ATOMIC_RELAXED);
    if (!__atomic_exchange_n(&wake->pending, 1UL, __ATOMIC_ACQ_REL))
        Signal(wake->owner, wake->signal_mask);

    return TRUE;

    AROS_INTFUNC_EXIT
}

static BOOL wifi_dat1_same_owner_cpu(const struct P4WifiDat1Wake *wake)
{
    return wake && wake->opened && FindTask(NULL) == wake->owner &&
           KrnGetCPUNumber() == wake->cpu;
}

static ULONG wifi_dat1_route_error(ULONG cpu, ULONG *detail)
{
    ULONG source;
    ULONG other = 1UL - cpu;
    ULONG value;

    /* Never take over an existing GPIO_INTR3 route on either hart. */
    value = WIFI_DAT1_MMIO(WIFI_DAT1_INTMTX_MAP(
        cpu, WIFI_DAT1_GPIO_INTR3_SOURCE)) & 0x3FUL;
    if (value != 0)
    {
        *detail = (cpu << 24) | value;
        return P4_WIFI_DAT1_ERROR_GPIO_INTR3_ROUTE_BUSY;
    }
    value = WIFI_DAT1_MMIO(WIFI_DAT1_INTMTX_MAP(
        other, WIFI_DAT1_GPIO_INTR3_SOURCE)) & 0x3FUL;
    if (value != 0)
    {
        *detail = (other << 24) | value;
        return P4_WIFI_DAT1_ERROR_GPIO_INTR3_ROUTE_BUSY;
    }

    /* CLIC line 24 is reserved only if no source on this hart uses it. */
    for (source = 0; source < WIFI_DAT1_INTMTX_SOURCES; source++)
    {
        ULONG mapped = WIFI_DAT1_MMIO(WIFI_DAT1_INTMTX_MAP(cpu, source)) &
                       0x3FUL;
        if (mapped == WIFI_DAT1_CLIC_LINE)
        {
            *detail = source;
            return P4_WIFI_DAT1_ERROR_CLIC_LINE_BUSY;
        }
    }

    return P4_WIFI_DAT1_ERROR_NONE;
}

static ULONG wifi_dat1_gpio15_irq_error(const struct P4WifiDat1Wake *wake,
                                        ULONG *detail)
{
    const ULONG pin15 = wifi_dat1_pin_read();
    ULONG other_ints = WIFI_DAT1_PIN_INT_ENA_M & ~WIFI_DAT1_PIN_INT3_ENA;

    /* Changing INT_TYPE would affect any other GPIO15 interrupt client. */
    if (pin15 & other_ints)
    {
        *detail = P4_WIFI_DAT1_GPIO_NUM;
        return P4_WIFI_DAT1_ERROR_DAT1_GPIO_IRQ_BUSY;
    }
    if ((pin15 & WIFI_DAT1_PIN_INT3_ENA) && (!wake || !wake->opened))
    {
        *detail = P4_WIFI_DAT1_GPIO_NUM;
        return P4_WIFI_DAT1_ERROR_DAT1_GPIO_IRQ_BUSY;
    }

    return P4_WIFI_DAT1_ERROR_NONE;
}

/* Run the bank-wide conflict scan once, before taking GPIO_INTR3 ownership. */
static ULONG wifi_dat1_gpio3_reservation_error(
    const struct P4WifiDat1Wake *wake, ULONG *detail)
{
    unsigned pin;
    ULONG error = wifi_dat1_gpio15_irq_error(wake, detail);

    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return error;

    for (pin = 0; pin <= 54; pin++)
    {
        ULONG value = wifi_dat1_read(WIFI_DAT1_PIN_REG(pin));
        if (pin != P4_WIFI_DAT1_GPIO_NUM &&
            (value & WIFI_DAT1_PIN_INT3_ENA))
        {
            *detail = pin;
            return P4_WIFI_DAT1_ERROR_GPIO_INTR3_PIN_BUSY;
        }
    }

    return P4_WIFI_DAT1_ERROR_NONE;
}

static ULONG wifi_dat1_output_error(ULONG *detail)
{
    ULONG enabled = wifi_dat1_read(WIFI_DAT1_GPIO_ENABLE) &
                    P4_WIFI_DAT1_STATUS_MASK;
    ULONG out = WIFI_DAT1_MMIO(P4_GPIO_BASE +
                   P4_GPIO_FUNC_OUT_SEL(P4_WIFI_DAT1_GPIO_NUM));

    /*
     * Input-only routing is the one-bit setup. In four-bit mode, host OEN
     * must release DAT1 whenever the SDIO host is not transmitting data.
     * P4 OEN_SEL=0 selects peripheral OEN; OEN/OUT inversion must be clear.
     */
    if (p4_wifi_dat1_output_is_safe(enabled != 0, out))
        return P4_WIFI_DAT1_ERROR_NONE;

    *detail = out;
    return P4_WIFI_DAT1_ERROR_DAT1_OUTPUT_UNSAFE;
}

static ULONG wifi_dat1_route_owned(const struct P4WifiDat1Wake *wake,
                                   ULONG *detail)
{
    ULONG value;

    value = WIFI_DAT1_MMIO(wake->route_address) & 0x3FUL;
    if (value != WIFI_DAT1_CLIC_LINE)
    {
        *detail = value;
        return P4_WIFI_DAT1_ERROR_ROUTE_CHANGED;
    }
    value = WIFI_DAT1_MMIO(WIFI_DAT1_INTMTX_MAP(
        1UL - wake->cpu, WIFI_DAT1_GPIO_INTR3_SOURCE)) & 0x3FUL;
    if (value != 0)
    {
        *detail = value;
        return P4_WIFI_DAT1_ERROR_ROUTE_CHANGED;
    }
    /* The complete matrix scan is done at open; keep packet-path checks O(1). */
    return P4_WIFI_DAT1_ERROR_NONE;
}

static BOOL wifi_dat1_arm_fail(struct P4WifiDat1Wake *wake,
                               ULONG error, ULONG detail)
{
    if (wake && wake->opened && FindTask(NULL) == wake->owner &&
        KrnGetCPUNumber() == wake->cpu)
        p4_wifi_dat1_disarm(wake);
    return wifi_dat1_fail(wake, error, detail);
}

BOOL p4_wifi_dat1_open(struct P4WifiDat1Wake *wake,
                       struct Task *owner, ULONG signal_mask)
{
    ULONG cpu;
    ULONG pin;
    ULONG iomux;
    ULONG iomux_in_enable;
    ULONG matrix;
    ULONG detail = 0;
    ULONG error;

    if (!wake)
        return FALSE;
    if (wake->opened)
        return wifi_dat1_fail(wake, P4_WIFI_DAT1_ERROR_BAD_ARGUMENT, 1);
    __builtin_memset(wake, 0, sizeof(*wake));
    if (!owner || !signal_mask ||
        (owner->tc_SigAlloc & signal_mask) != signal_mask)
        return wifi_dat1_fail(wake, P4_WIFI_DAT1_ERROR_BAD_ARGUMENT,
                              signal_mask);
    if (FindTask(NULL) != owner)
        return wifi_dat1_fail(wake, P4_WIFI_DAT1_ERROR_WRONG_OWNER, 0);

    cpu = KrnGetCPUNumber();
    if (cpu > 1)
        return wifi_dat1_fail(wake, P4_WIFI_DAT1_ERROR_BAD_CPU, cpu);

    error = wifi_dat1_route_error(cpu, &detail);
    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return wifi_dat1_fail(wake, error, detail);

    error = wifi_dat1_gpio3_reservation_error(NULL, &detail);
    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return wifi_dat1_fail(wake, error, detail);

    /* SDIO setup owns the mux and input enable. Observe, never remux, DAT1. */
    iomux = P4_IOMUX_BASE + P4_IOMUX_PIN(P4_WIFI_DAT1_GPIO_NUM);
    iomux_in_enable = (1UL << 9);
    if (!(WIFI_DAT1_MMIO(iomux) & iomux_in_enable))
        return wifi_dat1_fail(wake,
                              P4_WIFI_DAT1_ERROR_DAT1_INPUT_DISABLED, 0);
    error = wifi_dat1_output_error(&detail);
    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return wifi_dat1_fail(wake, error, detail);

    /* A caller supplies static or zeroed storage; no MMIO changed yet. */
    wake->owner = owner;
    wake->signal_mask = signal_mask;
    wake->cpu = cpu;
    wake->route_address = WIFI_DAT1_INTMTX_MAP(
        cpu, WIFI_DAT1_GPIO_INTR3_SOURCE);
    wake->route_before = WIFI_DAT1_MMIO(wake->route_address) & 0x3FUL;
    matrix = wake->route_address;

    pin = wifi_dat1_pin_read();
    wake->saved_pin_type = pin & WIFI_DAT1_PIN_INT_TYPE_M;
    pin &= ~(WIFI_DAT1_PIN_INT_TYPE_M | WIFI_DAT1_PIN_INT_ENA_M);
    pin |= WIFI_DAT1_PIN_INT_LOW_LEVEL << WIFI_DAT1_PIN_INT_TYPE_S;
    wifi_dat1_write(WIFI_DAT1_PIN_REG(P4_WIFI_DAT1_GPIO_NUM), pin);
    wifi_dat1_write(WIFI_DAT1_GPIO_STATUS_W1TC,
                    P4_WIFI_DAT1_STATUS_MASK);

    WIFI_DAT1_MMIO(matrix) = WIFI_DAT1_CLIC_LINE;
    __asm__ volatile("fence iorw, iorw" ::: "memory");

    wake->interrupt.is_Node.ln_Name = (STRPTR)"Wi-Fi DAT1 wake";
    wake->interrupt.is_Node.ln_Pri = 0;
    wake->interrupt.is_Code = (VOID_FUNC)P4WifiDat1Interrupt;
    wake->interrupt.is_Data = wake;
    wake->opened = TRUE;

    AddIntServer(INTB_KERNEL + WIFI_DAT1_CLIC_LINE, &wake->interrupt);
    if (!wake->interrupt.is_Node.ln_Succ)
    {
        ULONG value = wifi_dat1_pin_read();
        value &= ~(WIFI_DAT1_PIN_INT_TYPE_M | WIFI_DAT1_PIN_INT_ENA_M);
        value |= wake->saved_pin_type;
        wifi_dat1_write(WIFI_DAT1_PIN_REG(P4_WIFI_DAT1_GPIO_NUM), value);
        wifi_dat1_write(WIFI_DAT1_GPIO_STATUS_W1TC,
                        P4_WIFI_DAT1_STATUS_MASK);
        if ((WIFI_DAT1_MMIO(wake->route_address) & 0x3FUL) ==
            WIFI_DAT1_CLIC_LINE)
            WIFI_DAT1_MMIO(wake->route_address) = wake->route_before;
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        wake->opened = FALSE;
        return wifi_dat1_fail(wake,
                              P4_WIFI_DAT1_ERROR_IRQ_REGISTRATION,
                              WIFI_DAT1_CLIC_LINE);
    }

    /* Open deliberately leaves the pin interrupt disabled. */
    wake->armed = FALSE;
    return TRUE;
}

BOOL p4_wifi_dat1_arm(struct P4WifiDat1Wake *wake)
{
    ULONG pin;
    ULONG detail = 0;
    ULONG error;

    if (!wifi_dat1_same_owner_cpu(wake))
        return FALSE;
    error = wifi_dat1_route_owned(wake, &detail);
    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return wifi_dat1_arm_fail(wake, error, detail);
    error = wifi_dat1_gpio15_irq_error(wake, &detail);
    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return wifi_dat1_arm_fail(wake, error, detail);
    error = wifi_dat1_output_error(&detail);
    if (error != P4_WIFI_DAT1_ERROR_NONE)
        return wifi_dat1_arm_fail(wake, error, detail);

    Disable();
    pin = wifi_dat1_pin_read();
    if ((pin & WIFI_DAT1_PIN_INT_TYPE_M) !=
        (WIFI_DAT1_PIN_INT_LOW_LEVEL << WIFI_DAT1_PIN_INT_TYPE_S))
    {
        wifi_dat1_set_output3(FALSE);
        wake->armed = FALSE;
        Enable();
        return wifi_dat1_fail(wake,
                              P4_WIFI_DAT1_ERROR_DAT1_GPIO_IRQ_BUSY,
                              pin & WIFI_DAT1_PIN_INT_TYPE_M);
    }

    /* Remove stale data-bit status before re-enabling the level source. */
    wifi_dat1_write(WIFI_DAT1_GPIO_STATUS_W1TC,
                    P4_WIFI_DAT1_STATUS_MASK);
    wake->armed = TRUE;
    pin |= WIFI_DAT1_PIN_INT3_ENA;
    wifi_dat1_write(WIFI_DAT1_PIN_REG(P4_WIFI_DAT1_GPIO_NUM), pin);
    Enable();
    return TRUE;
}

void p4_wifi_dat1_disarm(struct P4WifiDat1Wake *wake)
{
    ULONG status;
    ULONG input;

    if (!wifi_dat1_same_owner_cpu(wake))
        return;

    Disable();
    wake->armed = FALSE;
    wifi_dat1_set_output3(FALSE);
    /* Preserve an idle-time assertion that raced with task-side disarm. */
    status = wifi_dat1_read(WIFI_DAT1_GPIO_STATUS);
    input = wifi_dat1_read(WIFI_DAT1_GPIO_IN);
    if (p4_wifi_dat1_status_is_ours(status) ||
        !(input & P4_WIFI_DAT1_STATUS_MASK))
        __atomic_store_n(&wake->pending, 1UL, __ATOMIC_RELEASE);
    wifi_dat1_write(WIFI_DAT1_GPIO_STATUS_W1TC,
                    P4_WIFI_DAT1_STATUS_MASK);
    Enable();
}

BOOL p4_wifi_dat1_pending(const struct P4WifiDat1Wake *wake)
{
    ULONG pending;
    ULONG input;

    if (!wake || !wake->opened)
        return FALSE;

    pending = __atomic_load_n(&wake->pending, __ATOMIC_ACQUIRE);
    input = wifi_dat1_read(WIFI_DAT1_GPIO_IN);
    return p4_wifi_dat1_event_or_low(
        pending != 0, (input & P4_WIFI_DAT1_STATUS_MASK) != 0);
}

BOOL p4_wifi_dat1_take(struct P4WifiDat1Wake *wake)
{
    ULONG pending;
    ULONG input;

    if (!wake || !wake->opened)
        return FALSE;

    pending = __atomic_exchange_n(&wake->pending, 0UL, __ATOMIC_ACQ_REL);
    input = wifi_dat1_read(WIFI_DAT1_GPIO_IN);
    pending |= __atomic_load_n(&wake->pending, __ATOMIC_ACQUIRE);
    return p4_wifi_dat1_event_or_low(
        pending != 0, (input & P4_WIFI_DAT1_STATUS_MASK) != 0);
}

void p4_wifi_dat1_close(struct P4WifiDat1Wake *wake)
{
    ULONG pin;

    if (!wifi_dat1_same_owner_cpu(wake))
        return;

    Disable();
    wake->armed = FALSE;
    wifi_dat1_set_output3(FALSE);
    Enable();

    RemIntServer(INTB_KERNEL + WIFI_DAT1_CLIC_LINE, &wake->interrupt);

    Disable();
    wifi_dat1_write(WIFI_DAT1_GPIO_STATUS_W1TC,
                    P4_WIFI_DAT1_STATUS_MASK);
    pin = wifi_dat1_pin_read();
    pin &= ~(WIFI_DAT1_PIN_INT_TYPE_M | WIFI_DAT1_PIN_INT_ENA_M);
    pin |= wake->saved_pin_type;
    wifi_dat1_write(WIFI_DAT1_PIN_REG(P4_WIFI_DAT1_GPIO_NUM), pin);

    /* Do not overwrite a route that another owner changed after open. */
    if ((WIFI_DAT1_MMIO(wake->route_address) & 0x3FUL) ==
        WIFI_DAT1_CLIC_LINE)
        WIFI_DAT1_MMIO(wake->route_address) = wake->route_before;
    __asm__ volatile("fence iorw, iorw" ::: "memory");

    wake->opened = FALSE;
    wake->owner = NULL;
    wake->signal_mask = 0;
    wake->pending = 0;
    Enable();
}

#else /* not a hosted-owner build for the slot1 SDIO Wi-Fi board */

BOOL p4_wifi_dat1_open(struct P4WifiDat1Wake *wake,
                       struct Task *owner, ULONG signal_mask)
{
    (void)wake;
    (void)owner;
    (void)signal_mask;
    return FALSE;
}

BOOL p4_wifi_dat1_arm(struct P4WifiDat1Wake *wake)
{
    (void)wake;
    return FALSE;
}

void p4_wifi_dat1_disarm(struct P4WifiDat1Wake *wake)
{
    (void)wake;
}

BOOL p4_wifi_dat1_pending(const struct P4WifiDat1Wake *wake)
{
    (void)wake;
    return FALSE;
}

BOOL p4_wifi_dat1_take(struct P4WifiDat1Wake *wake)
{
    (void)wake;
    return FALSE;
}

void p4_wifi_dat1_close(struct P4WifiDat1Wake *wake)
{
    (void)wake;
}

#endif
