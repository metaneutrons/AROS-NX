/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: Prepare the Ethernet MAC's surroundings before Exec.

    The MAC is a DesignWare GMAC and belongs to its SANA-II driver. What
    the driver cannot know is how this SoC wires it up, so the platform
    does that part here, once, at boot:

    - the bus clock on and the MAC reset, so its registers read sane;
    - RMII selected, with RX and TX clocked from the 50 MHz reference
      that comes in on the board's REF_CLK pin, divided for 100 Mbit/s;
    - the RMII data pins on their IO MUX function, and MDC/MDIO through
      the GPIO matrix;
    - the PHY taken through a reset pulse;
    - the MAC's interrupt source routed to a CLIC line of its own.

    The sequence is ESP-IDF's (esp_eth_mac_esp.c, emac_ll.h) for an
    external RMII clock. A boot log line reports the PHY's ID read over
    MDIO, which says the wiring above is right before any driver runs.
*/

#include <aros/ethernet.h>
#include <exec/types.h>
#include <inttypes.h>

#include "hardware.h"
#include "kernel_intern.h"

#if P4_BOARD_ETH_RMII

/* GMII address and data registers, for the one ID read below */
#define GMAC_MII_ADDR           0x0010
#define   GMAC_MII_BUSY         (1UL << 0)
#define   GMAC_MII_CR_S         2       /* CSR clock range */
/*
 * The slowest MDC the range field offers (CSR clock / 102), which keeps
 * MDC under the 2.5 MHz limit for any CSR clock up to 250 MHz; the read
 * over JTAG on 2026-11-29 used the same setting.
 */
#define   GMAC_MII_CR_SLOWEST   4
#define   GMAC_MII_GR_S         6
#define   GMAC_MII_PA_S         11
#define GMAC_MII_DATA           0x0014

static void say(const char *what)
{
    krnP4PutStr("[eth] ");
    krnP4PutStr(what);
}

static void wait_us(unsigned int us)
{
    uint64_t start = krnTimerCount();
    uint64_t duration = ((uint64_t)us * P4_SYSTIMER_HZ + 999999) / 1000000;

    while (krnTimerCount() - start < duration)
        ;
}

static void rmw(unsigned long addr, unsigned long clear, unsigned long set)
{
    p4_w32(addr, (p4_r32(addr) & ~clear) | set);
}

/* A pin onto an IO MUX function, as input too when it carries one */
static void pin_func(unsigned int pin, unsigned int func, int input)
{
    unsigned long iomux = P4_IOMUX_BASE + P4_IOMUX_PIN(pin);
    unsigned long v = p4_r32(iomux);

    v &= ~(P4_IOMUX_MCU_SEL_M | P4_IOMUX_FUN_PU | P4_IOMUX_FUN_PD
           | P4_IOMUX_FUN_IE | P4_IOMUX_FUN_DRV_M);
    v |= (unsigned long)func << P4_IOMUX_MCU_SEL_S;
    v |= 2UL << P4_IOMUX_FUN_DRV_S;
    if (input)
        v |= P4_IOMUX_FUN_IE;
    p4_w32(iomux, v);
}

/* The GPIO enable and level registers for a pin, low bank or high */
static void gpio_set(unsigned int pin, int high)
{
    if (pin < 32)
        p4_w32(P4_GPIO_BASE + (high ? P4_GPIO_OUT_W1TS : P4_GPIO_OUT_W1TC),
               1UL << pin);
    else
        p4_w32(P4_GPIO_BASE + (high ? P4_GPIO_OUT1_W1TS : P4_GPIO_OUT1_W1TC),
               1UL << (pin - 32));
}

static void gpio_output(unsigned int pin)
{
    if (pin < 32)
        p4_w32(P4_GPIO_BASE + P4_GPIO_ENABLE_W1TS, 1UL << pin);
    else
        p4_w32(P4_GPIO_BASE + P4_GPIO_ENABLE1_W1TS, 1UL << (pin - 32));
}

static void clocks_up(void)
{
    /* Bus clock on, then a reset pulse, before anything touches the MAC */
    rmw(P4_CLKRST_SOC_CLK_CTRL1, 0, P4_EMAC_SYS_CLK_EN);
    rmw(P4_LP_CLKRST_BASE + P4_LP_SDMMC_RST_CTRL, 0, P4_LP_EMAC_RST_EN);
    rmw(P4_LP_CLKRST_BASE + P4_LP_SDMMC_RST_CTRL, P4_LP_EMAC_RST_EN, 0);

    /* RMII, RX and TX from the reference pad, divided for 100 Mbit/s */
    rmw(P4_HPSYS_GMAC_CTRL0, P4_GMAC_PHY_INTF_SEL_M,
        (unsigned long)P4_GMAC_PHY_INTF_RMII << P4_GMAC_PHY_INTF_SEL_S);
    rmw(P4_CLKRST_PERI_CLK_CTRL00,
        P4_PAD_EMAC_REF_CLK_EN | P4_EMAC_RMII_CLK_SRC_M | P4_EMAC_RX_CLK_SRC,
        P4_EMAC_RMII_CLK_EN | P4_EMAC_RX_CLK_EN);
    rmw(P4_CLKRST_PERI_CLK_CTRL01,
        P4_EMAC_RX_CLK_DIV_M | P4_EMAC_TX_CLK_DIV_M | P4_EMAC_TX_CLK_SRC,
        ((unsigned long)P4_EMAC_RMII_DIV_100M << P4_EMAC_RX_CLK_DIV_S)
        | ((unsigned long)P4_EMAC_RMII_DIV_100M << P4_EMAC_TX_CLK_DIV_S)
        | P4_EMAC_TX_CLK_EN);
    rmw(P4_LP_CLKRST_HP_CLK_CTRL_R,
        P4_HP_PAD_EMAC_TX_CLK_EN | P4_HP_PAD_EMAC_RX_CLK_EN,
        P4_HP_PAD_EMAC_TXRX_CLK_EN);
}

static void pins_up(void)
{
    unsigned long v;

    pin_func(P4_BOARD_ETH_REFCLK_GPIO, P4_IOMUX_FUNC_EMAC, 1);
    pin_func(P4_BOARD_ETH_TX_EN_GPIO,  P4_IOMUX_FUNC_EMAC, 0);
    pin_func(P4_BOARD_ETH_TXD0_GPIO,   P4_IOMUX_FUNC_EMAC, 0);
    pin_func(P4_BOARD_ETH_TXD1_GPIO,   P4_IOMUX_FUNC_EMAC, 0);
    pin_func(P4_BOARD_ETH_CRS_DV_GPIO, P4_IOMUX_FUNC_EMAC, 1);
    pin_func(P4_BOARD_ETH_RXD0_GPIO,   P4_IOMUX_FUNC_EMAC, 1);
    pin_func(P4_BOARD_ETH_RXD1_GPIO,   P4_IOMUX_FUNC_EMAC, 1);

    /*
     * MDC is an output the GPIO enable governs. MDIO is driven by the MAC,
     * which also decides when it lets go, and read back from the same pin.
     */
    pin_func(P4_BOARD_ETH_MDC_GPIO, P4_IOMUX_FUNC_GPIO, 0);
    p4_w32(P4_GPIO_BASE + P4_GPIO_FUNC_OUT_SEL(P4_BOARD_ETH_MDC_GPIO),
           P4_SIG_MII_MDC_OUT | P4_GPIO_OEN_SEL);
    gpio_output(P4_BOARD_ETH_MDC_GPIO);

    pin_func(P4_BOARD_ETH_MDIO_GPIO, P4_IOMUX_FUNC_GPIO, 1);
    v = p4_r32(P4_IOMUX_BASE + P4_IOMUX_PIN(P4_BOARD_ETH_MDIO_GPIO));
    p4_w32(P4_IOMUX_BASE + P4_IOMUX_PIN(P4_BOARD_ETH_MDIO_GPIO),
           v | P4_IOMUX_FUN_PU);
    p4_w32(P4_GPIO_BASE + P4_GPIO_FUNC_OUT_SEL(P4_BOARD_ETH_MDIO_GPIO),
           P4_SIG_MII_MDO_OUT);
    p4_w32(P4_GPIO_BASE + P4_GPIO_FUNC_IN_SEL(P4_SIG_MII_MDI_IN),
           P4_BOARD_ETH_MDIO_GPIO | P4_GPIO_IN_SEL_EN);
}

/* PHY reset held low for 20 ms, then 50 ms to come up, as the JTAG probe did */
static void phy_reset(void)
{
    gpio_set(P4_BOARD_ETH_PHY_RESET_GPIO, 0);
    pin_func(P4_BOARD_ETH_PHY_RESET_GPIO, P4_IOMUX_FUNC_GPIO, 0);
    p4_w32(P4_GPIO_BASE + P4_GPIO_FUNC_OUT_SEL(P4_BOARD_ETH_PHY_RESET_GPIO),
           P4_GPIO_OUT_SEL_GPIO | P4_GPIO_OEN_SEL);
    gpio_output(P4_BOARD_ETH_PHY_RESET_GPIO);
    wait_us(20000);
    gpio_set(P4_BOARD_ETH_PHY_RESET_GPIO, 1);
    wait_us(50000);
}

/* One MDIO read, bounded; 0xFFFF if the bus never went idle */
static unsigned int mdio_read(unsigned int phy, unsigned int reg)
{
    uint64_t deadline;

    p4_w32(P4_EMAC_MAC_BASE + GMAC_MII_ADDR,
           ((unsigned long)phy << GMAC_MII_PA_S)
           | ((unsigned long)reg << GMAC_MII_GR_S)
           | ((unsigned long)GMAC_MII_CR_SLOWEST << GMAC_MII_CR_S)
           | GMAC_MII_BUSY);

    deadline = krnTimerCount() + P4_SYSTIMER_HZ / 100;      /* 10 ms */
    while (p4_r32(P4_EMAC_MAC_BASE + GMAC_MII_ADDR) & GMAC_MII_BUSY)
        if (krnTimerCount() > deadline)
            return 0xFFFF;

    return (unsigned int)(p4_r32(P4_EMAC_MAC_BASE + GMAC_MII_DATA) & 0xFFFF);
}

int krnP4EthernetUp(void)
{
    unsigned int id1, id2;

    clocks_up();
    pins_up();
    phy_reset();

    /* The driver adds its handler on this line; the source goes to it now */
    p4_w32(P4_INTMTX_MAP(P4_SOURCE_EMAC), P4_EMAC_LINE);

    id1 = mdio_read(P4_BOARD_ETH_PHY_ADDR, 2);
    id2 = mdio_read(P4_BOARD_ETH_PHY_ADDR, 3);

    say("GMAC ");
    krnP4PutHex32((uint32_t)p4_r32(P4_EMAC_MAC_BASE + P4_EMAC_VERSION));
    krnP4PutStr(", PHY ");
    krnP4PutDec(P4_BOARD_ETH_PHY_ADDR);
    krnP4PutStr(" id ");
    krnP4PutHex32((uint32_t)((id1 << 16) | id2));
    krnP4PutStr("\n");

    return (id1 != 0xFFFF && id1 != 0) ? 0 : -1;
}

/*
 * The RMII RX/TX clock dividers are outside the MAC, so a link at
 * 10 Mbit/s needs the platform to change them.
 */
static void set_link_speed(IPTR mac_base, ULONG mbps)
{
    unsigned long div;

    if (mac_base != P4_EMAC_MAC_BASE || (mbps != 10 && mbps != 100))
        return;
    div = mbps == 10 ? P4_EMAC_RMII_DIV_10M : P4_EMAC_RMII_DIV_100M;

    rmw(P4_CLKRST_PERI_CLK_CTRL01,
        P4_EMAC_RX_CLK_DIV_M | P4_EMAC_TX_CLK_DIV_M,
        (div << P4_EMAC_RX_CLK_DIV_S) | (div << P4_EMAC_TX_CLK_DIV_S));
}

const struct KrnEthernetOps __p4_ethernet_ops = { .set_link_speed = set_link_speed };

#else

int krnP4EthernetUp(void)
{
    return -1;
}

#endif
