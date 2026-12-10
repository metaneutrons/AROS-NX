/*
    Copyright (C) 2026, The AROS Development Team. All rights reserved.

    Desc: A flattened device tree for the devices drivers have to find.

    Nothing hands this SoC a device tree: the ROM and the second stage
    bootloader know nothing of one. Drivers shared with device-tree
    machines find their controller through KRN_FlattenedDeviceTree, so
    the kernel builds a small tree at boot and passes it in the boot
    tags. It describes only what such a driver asks for, and only values
    the platform already holds: register blocks and interrupt lines from
    hardware.h, board wiring from the board profile, the clock rate from
    the clock registers and the MAC address from eFuse.

    The format is the devicetree specification's, version 17: a header,
    an empty memory reservation map, the structure block and the strings.
*/

#include <exec/types.h>
#include <inttypes.h>

#include "hardware.h"
#include "kernel_intern.h"

#define FDT_MAGIC           0xd00dfeedU
#define FDT_BEGIN_NODE      1
#define FDT_END_NODE        2
#define FDT_PROP            3
#define FDT_END             9

#define FDT_HEADER_SIZE     40
#define FDT_RSVMAP_SIZE     16
#define FDT_STRUCT_MAX      768         /* bytes */
#define FDT_STRINGS_MAX     256

/* Phandles the tree refers to */
#define PHANDLE_SYSCLK      1
#define PHANDLE_CLIC        2

static uint32_t fdt_blob[(FDT_HEADER_SIZE + FDT_RSVMAP_SIZE
                          + FDT_STRUCT_MAX + FDT_STRINGS_MAX) / 4];

static uint32_t fdt_struct[FDT_STRUCT_MAX / 4];
static unsigned int fdt_slen;           /* structure block, in words */
static char fdt_strings[FDT_STRINGS_MAX];
static unsigned int fdt_strlen;
static int fdt_overflow;

static uint32_t be32(uint32_t v)
{
    return __builtin_bswap32(v);
}

static void put_word(uint32_t v)
{
    if (fdt_slen < FDT_STRUCT_MAX / 4)
        fdt_struct[fdt_slen++] = be32(v);
    else
        fdt_overflow = 1;
}

/* Bytes into the structure block, zero padded to a word */
static void put_bytes(const void *data, unsigned int len)
{
    const unsigned char *p = data;
    unsigned int i;

    for (i = 0; i < len; i += 4)
    {
        uint32_t w = 0;
        unsigned int j;

        for (j = 0; j < 4; j++)
            w = (w << 8) | ((i + j < len) ? p[i + j] : 0);
        put_word(w);
    }
}

static unsigned int str_len(const char *s)
{
    unsigned int n = 0;

    while (s[n])
        n++;
    return n;
}

/* A property name's offset in the strings block, added if new */
static uint32_t name_offset(const char *name)
{
    unsigned int off = 0, n = str_len(name);

    while (off < fdt_strlen)
    {
        unsigned int l = str_len(&fdt_strings[off]);

        if (l == n)
        {
            unsigned int i;

            for (i = 0; i < n && fdt_strings[off + i] == name[i]; i++)
                ;
            if (i == n)
                return off;
        }
        off += l + 1;
    }

    if (fdt_strlen + n + 1 > FDT_STRINGS_MAX)
    {
        fdt_overflow = 1;
        return 0;
    }
    for (off = 0; off <= n; off++)
        fdt_strings[fdt_strlen + off] = name[off];
    off = fdt_strlen;
    fdt_strlen += n + 1;
    return off;
}

static void begin_node(const char *name)
{
    put_word(FDT_BEGIN_NODE);
    put_bytes(name, str_len(name) + 1);
}

static void end_node(void)
{
    put_word(FDT_END_NODE);
}

static void prop(const char *name, const void *data, unsigned int len)
{
    put_word(FDT_PROP);
    put_word(len);
    put_word(name_offset(name));
    put_bytes(data, len);
}

static void prop_u32(const char *name, uint32_t v)
{
    uint32_t cell = be32(v);

    prop(name, &cell, 4);
}

static void prop_u32x2(const char *name, uint32_t a, uint32_t b)
{
    uint32_t cells[2] = { be32(a), be32(b) };

    prop(name, cells, 8);
}

/* A string, or a list of them given with their separating NULs */
static void prop_strs(const char *name, const char *s, unsigned int len)
{
    prop(name, s, len);
}

#define PROP_STR(name, lit)  prop_strs((name), (lit), sizeof(lit))

/* SYS_CLK, which clocks the MAC's control registers and so MDC */
static uint32_t sys_clock_hz(void)
{
    struct P4CPUClock c;
    uint32_t root;

    krnP4CPUClockRead(&c);
    root = (c.source == P4_HP_ROOT_SRC_CPLL) ? 360000000U : 40000000U;

    return root / c.cpu_div / c.mem_div / c.sys_div;
}

#if P4_BOARD_ETH_RMII
static void ethernet_node(void)
{
    uint32_t lo = (uint32_t)p4_r32(P4_EFUSE_BASE + 0x44);
    uint32_t hi = (uint32_t)p4_r32(P4_EFUSE_BASE + 0x48);
    unsigned char mac[6];

    /* The factory MAC, the same one ESP-IDF gives Ethernet on this chip */
    mac[0] = (unsigned char)(hi >> 8);
    mac[1] = (unsigned char)hi;
    mac[2] = (unsigned char)(lo >> 24);
    mac[3] = (unsigned char)(lo >> 16);
    mac[4] = (unsigned char)(lo >> 8);
    mac[5] = (unsigned char)lo;

    begin_node("ethernet@50098000");
    PROP_STR("compatible", "espressif,esp32p4-gmac\0snps,dwmac-3.70a");
    prop_u32x2("reg", (uint32_t)P4_EMAC_MAC_BASE, P4_EMAC_SIZE);
    prop_u32("interrupts", P4_EMAC_LINE);
    prop_u32("clocks", PHANDLE_SYSCLK);
    PROP_STR("clock-names", "stmmaceth");
    PROP_STR("phy-mode", "rmii");
    prop_u32("max-speed", P4_ETH_MAX_SPEED);
    /* ESP-IDF: "Rx FIFO is only 256B" (emac_hal_init_dma_default()) */
    prop_u32("rx-fifo-depth", 256);
    if ((hi | lo) != 0)
        prop("local-mac-address", mac, 6);

    begin_node("mdio");
    PROP_STR("compatible", "snps,dwmac-mdio");
    prop_u32("#address-cells", 1);
    prop_u32("#size-cells", 0);
    begin_node("ethernet-phy@1");
    prop_u32("reg", P4_BOARD_ETH_PHY_ADDR);
    end_node();
    end_node();

    end_node();
}
#endif

/* Build the tree; returns it, or NULL if it did not fit */
void *krnP4BuildFDT(void)
{
    unsigned char *blob = (unsigned char *)fdt_blob;
    uint32_t *hdr = fdt_blob;
    unsigned int off_struct, off_strings, total, i;

    fdt_slen = 0;
    fdt_strlen = 0;
    fdt_overflow = 0;

    begin_node("");
    prop_u32("#address-cells", 1);
    prop_u32("#size-cells", 1);
    PROP_STR("model", P4_BOARD_NAME);
    PROP_STR("compatible", "espressif,esp32p4");
    prop_u32("interrupt-parent", PHANDLE_CLIC);

    /*
     * An interrupt in this tree is a CLIC line, which is what the kernel's
     * IRQ numbers are; the platform routes each source to its line.
     */
    begin_node("interrupt-controller@20800000");
    PROP_STR("compatible", "espressif,esp32p4-clic");
    prop_u32x2("reg", (uint32_t)P4_CLIC_BASE, 0x2000);
    prop("interrupt-controller", NULL, 0);
    prop_u32("#interrupt-cells", 1);
    prop_u32("phandle", PHANDLE_CLIC);
    end_node();

    begin_node("sysclk");
    PROP_STR("compatible", "fixed-clock");
    prop_u32("#clock-cells", 0);
    prop_u32("clock-frequency", sys_clock_hz());
    prop_u32("phandle", PHANDLE_SYSCLK);
    end_node();

#if P4_BOARD_ETH_RMII
    ethernet_node();
#endif

    end_node();
    put_word(FDT_END);

    if (fdt_overflow)
        return NULL;

    off_struct = FDT_HEADER_SIZE + FDT_RSVMAP_SIZE;
    off_strings = off_struct + fdt_slen * 4;
    total = off_strings + ((fdt_strlen + 3) & ~3U);

    for (i = 0; i < sizeof(fdt_blob); i++)
        blob[i] = 0;
    for (i = 0; i < fdt_slen; i++)
        ((uint32_t *)(blob + off_struct))[i] = fdt_struct[i];
    for (i = 0; i < fdt_strlen; i++)
        blob[off_strings + i] = (unsigned char)fdt_strings[i];

    hdr[0] = be32(FDT_MAGIC);
    hdr[1] = be32(total);
    hdr[2] = be32(off_struct);
    hdr[3] = be32(off_strings);
    hdr[4] = be32(FDT_HEADER_SIZE);     /* memory reservation map */
    hdr[5] = be32(17);                  /* version */
    hdr[6] = be32(16);                  /* last compatible version */
    hdr[7] = be32(0);                   /* boot CPU */
    hdr[8] = be32(fdt_strlen);
    hdr[9] = be32(fdt_slen * 4);

    return fdt_blob;
}
