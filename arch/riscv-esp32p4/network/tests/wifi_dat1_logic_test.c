/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <assert.h>
#include <stdint.h>

#include "../wifi_dat1_logic.h"

int main(void)
{
    const uint32_t unrelated_pin = UINT32_C(1) << 14;
    const uint32_t dat1_pin = P4_WIFI_DAT1_STATUS_MASK;

    /* GPIO status is banked: another pin must not wake or be acknowledged. */
    assert(!p4_wifi_dat1_status_is_ours(unrelated_pin));
    assert(p4_wifi_dat1_status_ack_mask(unrelated_pin) == 0);
    assert(!p4_wifi_dat1_event_or_low(0, 1));
    assert(p4_wifi_dat1_event_or_low(1, 1));
    assert(p4_wifi_dat1_event_or_low(0, 0));

    /* A shared status word may contain both; acknowledge only DAT1. */
    assert(p4_wifi_dat1_status_is_ours(unrelated_pin | dat1_pin));
    assert(p4_wifi_dat1_status_ack_mask(unrelated_pin | dat1_pin) == dat1_pin);

    /* SDIO may set GPIO_ENABLE, but OEN_SEL=0 chooses peripheral OEN. */
    assert(p4_wifi_dat1_output_is_safe(0, 0));
    assert(p4_wifi_dat1_output_is_safe(1, P4_WIFI_DAT1_SDMMC_D1_OUT));
    assert(!p4_wifi_dat1_output_is_safe(
        1, P4_WIFI_DAT1_SDMMC_D1_OUT | P4_WIFI_DAT1_OEN_SEL));
    assert(!p4_wifi_dat1_output_is_safe(
        1, P4_WIFI_DAT1_SDMMC_D1_OUT | P4_WIFI_DAT1_OUT_INV_SEL));
    assert(!p4_wifi_dat1_output_is_safe(
        1, P4_WIFI_DAT1_SDMMC_D1_OUT | P4_WIFI_DAT1_OEN_INV_SEL));
    assert(!p4_wifi_dat1_output_is_safe(1, 2));

    return 0;
}
