/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * Minimal ESP-IDF attribute shim for the native NVS tool.
 */
#ifndef AROS_NVS_ESP_ATTR_H
#define AROS_NVS_ESP_ATTR_H

#if defined(__GNUC__)
#define IDF_DEPRECATED(message) __attribute__((deprecated(message)))
#else
#define IDF_DEPRECATED(message)
#endif

#endif
