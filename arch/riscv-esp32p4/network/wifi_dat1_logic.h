/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_DAT1_LOGIC_H
#define P4_WIFI_DAT1_LOGIC_H

#include <stdint.h>

#define P4_WIFI_DAT1_GPIO_NUM       15u
#define P4_WIFI_DAT1_STATUS_MASK    (UINT32_C(1) << P4_WIFI_DAT1_GPIO_NUM)
#define P4_WIFI_DAT1_OUT_SEL_MASK   UINT32_C(0x1ff)
#define P4_WIFI_DAT1_OEN_SEL        (UINT32_C(1) << 10)
#define P4_WIFI_DAT1_OUT_INV_SEL    (UINT32_C(1) << 9)
#define P4_WIFI_DAT1_OEN_INV_SEL    (UINT32_C(1) << 11)
#define P4_WIFI_DAT1_SDMMC_D1_OUT   UINT32_C(3)

/* The GPIO status register is shared by all pins. Claim and clear only DAT1. */
static inline int p4_wifi_dat1_status_is_ours(uint32_t status)
{
    return (status & P4_WIFI_DAT1_STATUS_MASK) != 0;
}

static inline int p4_wifi_dat1_event_or_low(int event_latched, int gpio_high)
{
    return event_latched || !gpio_high;
}

static inline uint32_t p4_wifi_dat1_status_ack_mask(uint32_t status)
{
    return status & P4_WIFI_DAT1_STATUS_MASK;
}

/*
 * ESP32-P4 OEN_SEL polarity: 1 selects GPIO_ENABLE, 0 selects peripheral OEN.
 * SDIO may set GPIO_ENABLE for the pad while still using the SDMMC peripheral
 * OEN. Reject matrix configurations that can invert DAT1's value or OEN.
 */
static inline int p4_wifi_dat1_output_is_safe(int gpio_output_enabled,
                                               uint32_t out_sel)
{
    const uint32_t inversions = P4_WIFI_DAT1_OUT_INV_SEL |
                                P4_WIFI_DAT1_OEN_INV_SEL;

    if (!gpio_output_enabled)
        return 1;

    return (out_sel & P4_WIFI_DAT1_OUT_SEL_MASK) ==
               P4_WIFI_DAT1_SDMMC_D1_OUT &&
           !(out_sel & (P4_WIFI_DAT1_OEN_SEL | inversions));
}

#endif /* P4_WIFI_DAT1_LOGIC_H */
