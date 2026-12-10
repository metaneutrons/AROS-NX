#ifndef P4_FLASHDEPLOY_PROTOCOL_H
#define P4_FLASHDEPLOY_PROTOCOL_H

#include <resources/flash.h>

/* Device commands used by FlashDeploy with pre-v2 firmware. */
#define P4FD_STATUS   0x7f30
#define P4FD_INSTALL  0x7f31
#define P4FD_CONFIRM  0x7f32

/* One complete ESP32-P4 app image, including the BSP linked into it. */
#define P4FD_APP_LIMIT 0x500000UL
#define P4FD_ESP_IMAGE_HEADER_BYTES 24
#define P4FD_ESP_IMAGE_SEGMENT_HEADER_BYTES 8
#define P4FD_ESP_IMAGE_MAX_SEGMENTS 16
#define P4FD_ESP_CHIP_ID 18

#endif
