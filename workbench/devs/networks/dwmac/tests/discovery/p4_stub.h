#ifndef DWMAC_DISCOVERY_TEST_P4_STUB_H
#define DWMAC_DISCOVERY_TEST_P4_STUB_H

#include <stdint.h>
#include <stddef.h>

#define P4_BOARD_ETH_RMII 1
#define P4_BOARD_ETH_PHY_ADDR 1
#define P4_BOARD_NAME "jc1060p470c-v1"
#define P4_HP_ROOT_SRC_CPLL 1
#define P4_EFUSE_BASE 0x50120000UL
#define P4_EMAC_MAC_BASE 0x50098000UL
#define P4_EMAC_SIZE 0x2000UL
#define P4_EMAC_LINE 23UL
#define P4_ETH_MAX_SPEED 100UL
#define P4_CLIC_BASE 0x20800000UL

struct P4CPUClock {
    uint32_t source;
    uint32_t cpu_div;
    uint32_t mem_div;
    uint32_t sys_div;
};

static void krnP4CPUClockRead(struct P4CPUClock *clock)
{
    clock->source = P4_HP_ROOT_SRC_CPLL;
    clock->cpu_div = 1;
    clock->mem_div = 1;
    clock->sys_div = 1;
}

static uint64_t p4_r32(uintptr_t address)
{
    (void)address;
    return 0;
}

#endif
