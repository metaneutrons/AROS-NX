#ifndef ESP32P4_BOARD_H
#define ESP32P4_BOARD_H

/* A SoC image must have exactly one board profile at compile time. */
#if defined(P4_BOARD_D1001) && P4_BOARD_D1001 == 1
#include "d1001.h"
#elif defined(P4_BOARD_JC1060P470C) && P4_BOARD_JC1060P470C == 1
#include "jc1060p470c.h"
#else
#error No supported ESP32-P4 board profile was selected
#endif

/* Apply the selected flash layout only after the physical board profile. */
#include "flash_layout.h"

/*
 * Optional capabilities default to absent, so a profile only names what its
 * board has. Every profile must state its panel, touch controller and SD
 * wiring explicitly; the checks below refuse a profile that does not.
 */
#ifndef P4_BOARD_PANEL_EXPANDER
#define P4_BOARD_PANEL_EXPANDER         0
#endif
#ifndef P4_BOARD_ETH_RMII
#define P4_BOARD_ETH_RMII               0
#endif
#ifndef P4_BOARD_WIFI_SDIO
#define P4_BOARD_WIFI_SDIO              0
#endif
#if P4_BOARD_WIFI_SDIO
#if !defined(P4_BOARD_WIFI_SLOT) || !defined(P4_BOARD_WIFI_CLK_GPIO) \
    || !defined(P4_BOARD_WIFI_CMD_GPIO) || !defined(P4_BOARD_WIFI_D0_GPIO) \
    || !defined(P4_BOARD_WIFI_D1_GPIO) || !defined(P4_BOARD_WIFI_D2_GPIO) \
    || !defined(P4_BOARD_WIFI_D3_GPIO) || !defined(P4_BOARD_WIFI_RESET_GPIO)
#error "an SDIO Wi-Fi board must declare its slot, pins and reset capability"
#endif
#if P4_BOARD_WIFI_SLOT != 1
#error "P4 Wi-Fi must not claim the slot0 read-only storage interface"
#endif
#if P4_BOARD_WIFI_RESET_GPIO < -1 || P4_BOARD_WIFI_RESET_GPIO > 54
#error "invalid P4 Wi-Fi reset GPIO"
#endif
#if P4_BOARD_WIFI_RESET_GPIO >= 0
#ifndef P4_BOARD_WIFI_RESET_ACTIVE_LEVEL
#error "a radio reset GPIO requires an explicit assertion level"
#endif
#if P4_BOARD_WIFI_RESET_ACTIVE_LEVEL != 0 && P4_BOARD_WIFI_RESET_ACTIVE_LEVEL != 1
#error "invalid P4 Wi-Fi reset assertion level"
#endif
#endif
#endif
#if !defined(P4_BOARD_PANEL_JD9365) && !defined(P4_BOARD_PANEL_JD9165)
#error "board profile names no panel controller"
#endif
#if !defined(P4_BOARD_TOUCH_GSL3670) && !defined(P4_BOARD_TOUCH_GT911)
#error "board profile names no touch controller"
#endif
#if !defined(P4_BOARD_TOUCH_I2C_PORT) || !defined(P4_BOARD_TOUCH_SDA_GPIO) \
    || !defined(P4_BOARD_TOUCH_SCL_GPIO) || !defined(P4_BOARD_TOUCH_I2C_HZ) \
    || !defined(P4_BOARD_TOUCH_ADDR)
#error "board profile must state the touch controller's bus and address"
#endif
#if defined(P4_BOARD_TOUCH_GSL3670) && (!defined(P4_BOARD_TOUCH_FW_BYTES) \
    || !defined(P4_BOARD_TOUCH_RAW_W) || !defined(P4_BOARD_TOUCH_FW_PATH))
#error "a GSL3670 board must state its firmware image and raw range"
#endif
#if !defined(P4_BOARD_SD_HAS_DETECT) || !defined(P4_BOARD_SD_HAS_POWER_GPIO)
#error "board profile must state its SD detect and power wiring"
#endif
#if P4_BOARD_PANEL_ROTATE != 0 && P4_BOARD_PANEL_ROTATE != 90
#error "P4_BOARD_PANEL_ROTATE must be 0 or 90"
#endif

#endif
