/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.
*/
#include <assert.h>
#include "clock_plan.h"

int p4sdmmc_fixed_clock_plan(uint32_t, unsigned, int,
                            struct p4sdmmc_clock_plan *);

typedef int (*planner)(uint32_t, unsigned, int, struct p4sdmmc_clock_plan *);

static void expect(planner plan_clock, uint32_t request, unsigned parent,
                   int peer, unsigned divider, unsigned card, uint32_t rate)
{
    struct p4sdmmc_clock_plan result;
    assert(plan_clock(request, parent, peer, &result));
    assert(result.host_div == divider && result.card_div == card);
    assert(result.actual_hz == rate);
}

int main(void)
{
    /* Storage configures the parent first. The default must keep the original
     * timing, including the resulting ceiling for a second slot. */
    expect(p4sdmmc_clock_plan, 400000, 0, 0, 10, 20, 400000);
    expect(p4sdmmc_clock_plan, 25000000, 10, 0, 7, 0, 22857142);
    expect(p4sdmmc_clock_plan, 40000000, 7, 1, 7, 0, 22857142);

    /* A 40 MHz common parent supplies identification and normal I/O for both
     * slots. The peer's clock source remains fixed throughout negotiation. */
    expect(p4sdmmc_fixed_clock_plan, 400000, 0, 0, 4, 50, 400000);
    expect(p4sdmmc_fixed_clock_plan, 25000000, 4, 0, 4, 1, 20000000);
    expect(p4sdmmc_fixed_clock_plan, 400000, 4, 1, 4, 50, 400000);
    expect(p4sdmmc_fixed_clock_plan, 4000000, 4, 1, 4, 5, 4000000);
    expect(p4sdmmc_fixed_clock_plan, 40000000, 4, 1, 4, 0, 40000000);

    /* An already running peer takes precedence over the preferred parent. */
    expect(p4sdmmc_fixed_clock_plan, 40000000, 7, 1, 7, 0, 22857142);
    return 0;
}
