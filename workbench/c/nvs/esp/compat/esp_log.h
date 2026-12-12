/*
 * Copyright (c) 2026, The AROS Development Team. All rights reserved.
 *
 * NVS log calls are intentionally silent in the native tool.
 */
#ifndef AROS_NVS_ESP_LOG_H
#define AROS_NVS_ESP_LOG_H

#define ESP_LOGE(tag, format, ...) ((void)(tag))
#define ESP_LOGW(tag, format, ...) ((void)(tag))
#define ESP_LOGI(tag, format, ...) ((void)(tag))
#define ESP_LOGD(tag, format, ...) ((void)(tag))
#define ESP_LOGV(tag, format, ...) ((void)(tag))

#endif
