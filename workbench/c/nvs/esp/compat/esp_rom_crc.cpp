/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * Implements the IDF ROM CRC-32/LE update convention (no final xor).
 */
#include "esp_rom_crc.h"

extern "C" uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *buffer, uint32_t length)
{
    crc = ~crc;
    while (length-- != 0) {
        crc ^= *buffer++;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
        }
    }
    return ~crc;
}
