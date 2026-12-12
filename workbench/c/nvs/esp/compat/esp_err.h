/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * Minimal ESP-IDF error definitions used by the vendored NVS storage engine.
 */
#ifndef AROS_NVS_ESP_ERR_H
#define AROS_NVS_ESP_ERR_H

#include <stdint.h>

typedef int32_t esp_err_t;

#define ESP_OK                              0
#define ESP_FAIL                           -1
#define ESP_ERR_NO_MEM                     0x101
#define ESP_ERR_INVALID_ARG                0x102
#define ESP_ERR_INVALID_STATE              0x103
#define ESP_ERR_NOT_SUPPORTED              0x106
#define ESP_ERR_FLASH_OP_FAIL              0x10d

#endif
