#ifndef P4_HOSTED_WIFI_H
#define P4_HOSTED_WIFI_H

/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */

#include "hosted_rpc.h"

/* Defensive bound for one nested request/response protobuf body. */
#define P4_HOSTED_WIFI_MAX_BODY_SIZE 256u

/* Field names and types follow wifi_init_config in esp_hosted_rpc.proto.
 * Runtime owners supply and validate values; this codec supplies no defaults. */
struct p4_hosted_wifi_protocol {
    int32_t status;
    uint8_t protocol_bitmap;
};

#define P4_HOSTED_WIFI_STA_PROTOCOL_BGN 7u

struct p4_hosted_wifi_config {
    int32_t static_rx_buf_num;
    int32_t dynamic_rx_buf_num;
    int32_t tx_buf_type;
    int32_t static_tx_buf_num;
    int32_t dynamic_tx_buf_num;
    int32_t cache_tx_buf_num;
    int32_t csi_enable;
    int32_t ampdu_rx_enable;
    int32_t ampdu_tx_enable;
    int32_t amsdu_tx_enable;
    int32_t nvs_enable;
    int32_t nano_enable;
    int32_t rx_ba_win;
    int32_t wifi_task_core_id;
    int32_t beacon_max_len;
    int32_t mgmt_sbuf_num;
    uint64_t feature_caps;
    unsigned sta_disconnected_pm;
    int32_t espnow_max_encrypt_num;
    int32_t magic;
};

/* Encode a WifiInit request (ID 278), explicitly serializing all 20 config
 * fields, including zero values. Signed int32 values use protobuf's canonical
 * sign-extended varint representation. uid must be nonzero. Refusal leaves
 * bytes and *written unchanged; caller-owned config is never modified. */
int p4_hosted_wifi_init_request(uint32_t uid,
                                const struct p4_hosted_wifi_config *config,
                                uint8_t *bytes, size_t capacity,
                                size_t *written);

/* Encode only the empty WifiDeinit (279), WifiStart (280), or WifiStop (281)
 * request body. uid must be nonzero. */
int p4_hosted_wifi_simple_request(uint32_t request_id, uint32_t uid,
                                  uint8_t *bytes, size_t capacity,
                                  size_t *written);

/* Encode SetMode (260) for STA mode (mode value 1) only. uid must be nonzero. */
int p4_hosted_wifi_set_mode_request(uint32_t uid, int32_t mode,
                                    uint8_t *bytes, size_t capacity,
                                    size_t *written);
/* Encode WifiSetStorage (313) with WIFI_STORAGE_RAM only, so the peer keeps
 * the station configuration, including credentials, out of its flash. The
 * peer firmware decides whether it honours this; it is hardening, not proof.
 * uid must be nonzero. */
int p4_hosted_wifi_set_storage_ram_request(uint32_t uid, uint8_t *bytes,
                                          size_t capacity, size_t *written);
/* Encode WifiSetPs (270) with WIFI_PS_NONE only: the peer stays awake, so
 * the AP does not buffer frames until the next beacon wake-up. */
int p4_hosted_wifi_set_ps_none_request(uint32_t uid, uint8_t *bytes,
                                      size_t capacity, size_t *written);
/* FeatureControl (387) for the Bluetooth feature: BT_Init (1), BT_Enable (3)
 * or BT_Disable (4). The coprocessor treats each as a no-op when the
 * controller is already in that state. Reply status via
 * p4_hosted_wifi_status_response. */
#define P4_HOSTED_FEATURE_CONTROL_REQUEST 387u
#define P4_HOSTED_BT_COMMAND_INIT 1u
#define P4_HOSTED_BT_COMMAND_ENABLE 3u
#define P4_HOSTED_BT_COMMAND_DISABLE 4u
int p4_hosted_bt_feature_request(uint32_t uid, uint8_t command,
                                 uint8_t *bytes, size_t capacity,
                                 size_t *written);
/* Legacy WifiSetProtocol(297)/WifiGetProtocol(298), fixed to STA interface
 * zero. The B/G/N profile sets the exact legacy bitmap 7 and does not change
 * the generic radio default unless its build policy explicitly calls these. */
int p4_hosted_wifi_set_sta_protocol_request(uint32_t uid,
                                    uint8_t *bytes, size_t capacity,
                                    size_t *written);
int p4_hosted_wifi_get_sta_protocol_request(uint32_t uid,
                                    uint8_t *bytes, size_t capacity,
                                    size_t *written);
int p4_hosted_wifi_get_sta_protocol_response(const struct p4_hosted_rpc *rpc,
                                    uint32_t expected_uid,
                                    struct p4_hosted_wifi_protocol *protocol);
int p4_hosted_wifi_bgn_profile_confirmed(int32_t status,
                                         uint8_t protocol_bitmap);

/* Decode the status field in the response to one supported request ID.
 * expected_uid must be nonzero; response type, corresponding response ID and
 * UID must match exactly. An omitted proto3 status is zero. Unknown bounded
 * fields are skipped; duplicate status, malformed values, groups, and bodies
 * over P4_HOSTED_WIFI_MAX_BODY_SIZE are rejected. Refusal leaves *status
 * unchanged; status must not overlap rpc or its nested payload. */
int p4_hosted_wifi_status_response(const struct p4_hosted_rpc *rpc,
                                   uint32_t expected_request_id,
                                   uint32_t expected_uid, int32_t *status);

#endif
