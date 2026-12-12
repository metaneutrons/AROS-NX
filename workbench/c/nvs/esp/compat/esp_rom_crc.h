/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * CRC function compatible with ESP-IDF's esp_rom_crc32_le interface.
 */
#ifndef AROS_NVS_ESP_ROM_CRC_H
#define AROS_NVS_ESP_ROM_CRC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *buffer, uint32_t length);

#ifdef __cplusplus
}
#endif

#endif
