#ifndef ESP32P4_BOARD_JC1060P470C_H
#define ESP32P4_BOARD_JC1060P470C_H

/*
 * Guition JC1060P470C (_I_W_Y; sold as JC1060WP470C): JC-ESP32P4-M3 module
 * with an ESP32-P4NRW32 (32 MB PSRAM in package), 16 MB flash and an
 * ESP32-C6 on SDIO; 7" 1024 x 600 JD9165BA MIPI-DSI panel, GT911 touch.
 *
 * Sources, all in the vendor package (JC1060WP470C/): schematic
 * 5-Schematic/JC1060P470C_I_W_Y-V1.0.pdf, the ESP-IDF 5.5.4 demos'
 * esp32_p4_function_ev_board.c and sdkconfig, and the panel dtsi. Every
 * value below is read from those, not measured on this port; the first
 * boot gate on the board is still open (ROADMAP D1, J rows).
 *
 * USB-C "USB2" is the P4's USB-Serial-JTAG (GPIO24/25), the console. RESET
 * (SW2) drives CHIP_PU and BOOT (SW1) GPIO35, so the board can always be
 * hard reset and forced into the ROM loader by hand.
 */
/*
 * Two panel batches, one board ID each (board.mk): v1 is the vendor's
 * "Old_Panel", v2 its "New_Panel". Only the init table and the old batch's
 * horizontal back porch differ.
 */
#if defined(P4_JC1060_PANEL_V1)
#define P4_BOARD_NAME                   "jc1060p470c-v1"
#elif defined(P4_JC1060_PANEL_V2)
#define P4_BOARD_NAME                   "jc1060p470c-v2"
#else
#error "JC1060P470C needs P4_JC1060_PANEL_V1 or _V2 (board.mk)"
#endif
#define P4_BOARD_FLASH_BYTES            0x01000000UL
#define P4_BOARD_PARTITION_OFFSET       0x00008000UL
#define P4_BOARD_BSP_PART_TYPE          0x40
#define P4_BOARD_BSP_PART_LABEL         "arosbsp"
#define P4_BOARD_CONSOLE_USB            1

/* In-package PSRAM on VO2, as the vendor sdkconfig selects (1800 mV). */
#define P4_BOARD_PSRAM_LDO_CHANNEL       2
#define P4_BOARD_PSRAM_LDO_MV            1800

/*
 * Panel: JD9165BA, native 1024 x 600 landscape, so no rotation. Straps on
 * the FPC fix the scan direction (UPDN high, SHLR low); the vendor driver
 * sends MADCTL 0 and no mirror. The LCD bias boost runs whenever 3V3 is
 * up, so there is no power-enable line, and the DSI PHY is on VO3 at
 * 2.5 V like the D1001's.
 */
#define P4_BOARD_PANEL_JD9165           1
#define P4_BOARD_PANEL_H_RES            1024
#define P4_BOARD_PANEL_V_RES            600
#define P4_BOARD_PANEL_ROTATE           0
#define P4_BOARD_PANEL_LANES            2
#define P4_BOARD_PANEL_LANE_MBPS        750
/*
 * The D-PHY PLL reference is PLL_F20M (20 MHz) on this silicon; the vendor
 * firmware's and this port's clock registers agree (JTAG, 2026-10-03), and
 * ESP-IDF computes N = 4, M = 150 for 750 Mbit/s against it.
 */
#define P4_BOARD_DSI_PLLREF_MHZ         20
/*
 * The vendor asks for 52 MHz; ESP-IDF rounds PLL_F240M / 52 to the divider
 * 5, so the demos run at 48 MHz, inside the panel's 40.8-67.2 MHz range.
 * This port takes the same 48 MHz directly (about 56 Hz refresh).
 */
#define P4_BOARD_PANEL_DPI_MHZ          48
/* ...and times the host against the requested 52 MHz, shortening the bridge
   line to 1241 pixels. The factory firmware's registers, read over JTAG on
   2026-10-03, are exactly these (HSA 43, HBP 245, HLINE 2423, bridge 1241). */
#define P4_BOARD_PANEL_DPI_NOMINAL_MHZ  52
#define P4_BOARD_PANEL_HSYNC            24
#ifdef P4_JC1060_PANEL_V1
#define P4_BOARD_PANEL_HBP              160     /* IDF demo; Arduino differs */
#else
#define P4_BOARD_PANEL_HBP              136     /* dtsi and datasheet */
#endif
#define P4_BOARD_PANEL_HFP              160
#define P4_BOARD_PANEL_VSYNC            2
#define P4_BOARD_PANEL_VBP              21
#define P4_BOARD_PANEL_VFP              12

/*
 * Panel reset: the schematic routes FPC1 pin 4 "LCD_RST" to GPIO0 and the
 * vendor BSP header agrees; two other demos name GPIO5 and GPIO27, which
 * the first hardware run has to rule out. Active low.
 */
#define P4_BOARD_PANEL_RESET_GPIO       0
/* MP3202 boost enable, 10 k pull-down: off until driven, active high. */
#define P4_BOARD_BACKLIGHT_GPIO         23
/* Fixed level until brightness is a runtime setting (Fabian, 2026-10-04). */
#define P4_BOARD_BACKLIGHT_PERCENT      50

/*
 * Touch: GT911 on the panel FPC, I2C on GPIO7/8 with 5.1 k pull-ups (the
 * bus also carries the ES8311 at 0x18, the RX8025T RTC and the camera's
 * SCCB). INT and RST are wired to GPIO21/22; the level of INT while RST
 * rises selects address 0x5D (low) or 0x14 (high). The panel is not
 * rotated, so raw X/Y map straight to the screen; the range comes from
 * the controller's own configuration at probe time.
 */
#define P4_BOARD_TOUCH_GT911            1
/* I2C controller 1, as the vendor uses (I2C_NUM_1). Controller 0 failed at
   100 kHz and lost arbitration at 10 kHz here (2026-10-04). */
#define P4_BOARD_TOUCH_I2C_PORT         1
#define P4_BOARD_I2C0_SDA_GPIO          7
#define P4_BOARD_I2C0_SCL_GPIO          8
#define P4_BOARD_TOUCH_SDA_GPIO         P4_BOARD_I2C0_SDA_GPIO
#define P4_BOARD_TOUCH_SCL_GPIO         P4_BOARD_I2C0_SCL_GPIO
#define P4_BOARD_TOUCH_I2C_HZ           100000
#define P4_BOARD_TOUCH_ADDR             0x5D
#define P4_BOARD_TOUCH_ADDR_ALT         0x14
#define P4_BOARD_TOUCH_IRQ_GPIO         21
#define P4_BOARD_TOUCH_RST_GPIO         22
#define P4_BOARD_TOUCH_MIRROR_Y         0
#define P4_BOARD_TOUCH_X_MIN            10U     /* left edge reads 6-11 */
#define P4_BOARD_TOUCH_X_MAX            1023U
/* Edge sweep 2026-10-04 (P4_TOUCH_EDGE_TRACE): the top edge reads 14-17
   raw, rarely 0-5 in the corner; the left edge 6-11; right and bottom
   reach 1023 and 599. Y from 16 lets the pointer reach row 0 and the menu
   bar; X from 10 reaches column 0 (Fabian). */
#define P4_BOARD_TOUCH_Y_MIN            16U
#define P4_BOARD_TOUCH_Y_MAX            599U

/*
 * MicroSD: slot 0 IOMUX pins 39-44, 4-bit, like the D1001. There is no
 * card-detect contact, and the card supply (VO4 through a P-FET whose gate
 * is tied low) is always on: the GPIO45 control resistor is not fitted.
 */
#define P4_BOARD_SD_HAS_DETECT          0
#define P4_BOARD_SD_HAS_POWER_GPIO      0

/* Wi-Fi: ESP32-C6 on SDMMC slot 1 via the GPIO matrix. Reference:
 * cheops/JC1060P470C_I_W, commit 6304eddef32a33aa9d9a85e971e39dfb24c3cca3,
 * schematic page 4 (P4 side); Fabian selected this WLAN reference 2026-10-10.
 * C6-side GPIO numbers are different and must not be used on the P4.
 * These are wiring declarations only: no radio initialization is enabled.
 * The vendor JC1060P470C_I_W_Y-V1.0 schematic (2025-09-06) connects
 * P4 GPIO54 to C6_CHIP_PU, with R81 pull-up and C64 settling capacitor.
 * CHIP_PU low disables/resets the C6; high releases it. This is independent
 * of the P4 reset and of SDIO CCCR function reset. */
#define P4_BOARD_WIFI_SDIO              1
#define P4_BOARD_WIFI_SLOT              1
#define P4_BOARD_WIFI_CLK_GPIO          18
#define P4_BOARD_WIFI_CMD_GPIO          19
#define P4_BOARD_WIFI_D0_GPIO           14
#define P4_BOARD_WIFI_D1_GPIO           15
#define P4_BOARD_WIFI_D2_GPIO           16
#define P4_BOARD_WIFI_D3_GPIO           17
#define P4_BOARD_WIFI_RESET_GPIO        54
#define P4_BOARD_WIFI_RESET_ACTIVE_LEVEL 0

/*
 * Ethernet: IP101GRI PHY on RMII, at MDIO address 1. The vendor's ESP-IDF
 * Ethernet demo (sdkconfig) names MDC 31, MDIO 52, PHY reset 51 and
 * address 1, and takes ESP-IDF's ESP32-P4 defaults for the rest: the 50 MHz
 * reference comes in on GPIO50, and the data pins are TX_EN 49, TXD0 34,
 * TXD1 35, CRS_DV 28, RXD0 29, RXD1 30, all on IO MUX function 3. JTAG on
 * 2026-11-29 confirmed the PHY's ID (0x0243/0x0C54) at address 1 and a
 * clock on GPIO50.
 *
 * TXD1 shares GPIO35 with the BOOT button. The ROM samples it only at
 * reset; holding BOOT while the link is up disturbs transmission.
 */
#define P4_BOARD_ETH_RMII               1
#define P4_BOARD_ETH_PHY_ADDR           1
#define P4_BOARD_ETH_MDC_GPIO           31
#define P4_BOARD_ETH_MDIO_GPIO          52
#define P4_BOARD_ETH_PHY_RESET_GPIO     51
#define P4_BOARD_ETH_REFCLK_GPIO        50
#define P4_BOARD_ETH_TX_EN_GPIO         49
#define P4_BOARD_ETH_TXD0_GPIO          34
#define P4_BOARD_ETH_TXD1_GPIO          35
#define P4_BOARD_ETH_CRS_DV_GPIO        28
#define P4_BOARD_ETH_RXD0_GPIO          29
#define P4_BOARD_ETH_RXD1_GPIO          30

/*
 * The flash volume has a partition of its own (jc1060p470c-partitions.csv):
 * the development layout without OTA, where the core is the factory app
 * (1 MB), the package has arosbsp (4 MB), the read-only system volume
 * arosdisk the next 10.375 MB and the writable settings volume arosenv the
 * last 512 KB.
 */
#define P4_BOARD_FLASHDISK_PART_TYPE   0x41
#define P4_BOARD_FLASHDISK_PART_LABEL  "arosdisk"
#define P4_BOARD_FLASHDISK_SIZE        0x00A60000UL
#define P4_BOARD_FLASHENV_PART_TYPE    0x41
#define P4_BOARD_FLASHENV_PART_LABEL   "arosenv"
#define P4_BOARD_FLASHENV_SIZE         0x00080000UL

#endif
