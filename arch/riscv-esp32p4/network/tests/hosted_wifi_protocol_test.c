/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <stdio.h>
#include <string.h>

#include "hosted_rpc.h"
#include "hosted_wifi.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", \
                __FILE__, __LINE__, #condition); \
        return 0; \
    } \
} while (0)

static int decode_request(const uint8_t *bytes, size_t size,
                          uint32_t request_id, uint32_t uid,
                          const uint8_t *payload, size_t payload_size)
{
    struct p4_hosted_rpc rpc;
    if (!p4_hosted_rpc_decode(bytes, size, &rpc)) return 0;
    return rpc.msg_type == P4_HOSTED_RPC_TYPE_REQUEST &&
        rpc.msg_id == request_id && rpc.uid == uid &&
        rpc.payload_size == payload_size &&
        (!payload_size || memcmp(rpc.payload, payload, payload_size) == 0);
}

static int make_response(uint32_t response_id, uint32_t uid,
                         const uint8_t *payload, size_t payload_size,
                         uint8_t *bytes, size_t capacity, size_t *written)
{
    struct p4_hosted_rpc response;
    response.msg_type = P4_HOSTED_RPC_TYPE_RESPONSE;
    response.msg_id = response_id;
    response.uid = uid;
    response.payload = payload;
    response.payload_size = payload_size;
    return p4_hosted_rpc_encode(bytes, capacity, &response, written);
}

static int test_legacy_sta_protocol_requests(void)
{
    uint8_t bytes[64], expected_set[] = {0x10u, 0x07u};
    size_t written = 0;

    CHECK(p4_hosted_wifi_set_sta_protocol_request(0x10203040u,
          bytes, sizeof(bytes), &written));
    CHECK(decode_request(bytes, written, 297u, 0x10203040u,
                         expected_set, sizeof(expected_set)));

    CHECK(p4_hosted_wifi_get_sta_protocol_request(0x10203041u,
          bytes, sizeof(bytes), &written));
    CHECK(decode_request(bytes, written, 298u, 0x10203041u, NULL, 0u));

    memset(bytes, 0xa5, sizeof(bytes));
    written = 0x1234u;
    CHECK(!p4_hosted_wifi_get_sta_protocol_request(0u,
          bytes, sizeof(bytes), &written));
    CHECK(bytes[0] == 0xa5u && written == 0x1234u);
    return 1;
}

static int test_set_response_is_status_checked(void)
{
    const uint8_t accepted[] = {0x08u, 0x00u};
    const uint8_t rejected[] = {0x08u, 0x01u};
    struct p4_hosted_rpc rpc;
    int32_t status = -1;

    rpc.msg_type = P4_HOSTED_RPC_TYPE_RESPONSE;
    rpc.msg_id = 553u;
    rpc.uid = 7u;
    rpc.payload = accepted;
    rpc.payload_size = sizeof(accepted);
    CHECK(p4_hosted_wifi_status_response(&rpc, 297u, 7u, &status));
    CHECK(status == 0);

    rpc.payload = rejected;
    rpc.payload_size = sizeof(rejected);
    CHECK(p4_hosted_wifi_status_response(&rpc, 297u, 7u, &status));
    CHECK(status == 1);
    CHECK(!p4_hosted_wifi_bgn_profile_confirmed(status, 7u));

    status = 0x12345678;
    CHECK(!p4_hosted_wifi_status_response(&rpc, 297u, 8u, &status));
    CHECK(status == 0x12345678);
    return 1;
}

static int test_get_response_readback_fails_closed(void)
{
    uint8_t wire[128];
    size_t written = 0;
    struct p4_hosted_rpc rpc;
    struct p4_hosted_wifi_protocol protocol = {-77, 0xa5u};
    const uint8_t omitted_status[] = {0x10u, 0x07u};
    const uint8_t explicit_ok[] = {0x08u, 0x00u, 0x10u, 0x07u};
    const uint8_t rejected[] = {0x08u, 0x01u, 0x10u, 0x07u};
    const uint8_t wrong_bitmap[] = {0x10u, 0x47u};
    const uint8_t duplicate_bitmap[] = {0x10u, 0x07u, 0x10u, 0x07u};
    const uint8_t malformed_bitmap[] = {0x13u, 0x07u};

    CHECK(make_response(554u, 99u, omitted_status, sizeof(omitted_status),
                        wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(p4_hosted_wifi_bgn_profile_confirmed(protocol.status,
                                               protocol.protocol_bitmap));

    CHECK(make_response(554u, 99u, explicit_ok, sizeof(explicit_ok),
                        wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(p4_hosted_wifi_bgn_profile_confirmed(protocol.status,
                                               protocol.protocol_bitmap));

    CHECK(make_response(554u, 99u, rejected, sizeof(rejected),
                        wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(!p4_hosted_wifi_bgn_profile_confirmed(protocol.status,
                                                protocol.protocol_bitmap));

    CHECK(make_response(554u, 99u, wrong_bitmap, sizeof(wrong_bitmap),
                        wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(!p4_hosted_wifi_bgn_profile_confirmed(protocol.status,
                                                protocol.protocol_bitmap));

    CHECK(make_response(554u, 99u, NULL, 0u, wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(!p4_hosted_wifi_bgn_profile_confirmed(protocol.status,
                                                protocol.protocol_bitmap));

    protocol.status = -77;
    protocol.protocol_bitmap = 0xa5u;
    CHECK(make_response(554u, 99u, duplicate_bitmap,
                        sizeof(duplicate_bitmap), wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(!p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(protocol.status == -77 && protocol.protocol_bitmap == 0xa5u);

    CHECK(make_response(554u, 99u, malformed_bitmap,
                        sizeof(malformed_bitmap), wire, sizeof(wire), &written));
    CHECK(p4_hosted_rpc_decode(wire, written, &rpc));
    CHECK(!p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    CHECK(protocol.status == -77 && protocol.protocol_bitmap == 0xa5u);

    rpc.msg_id = 553u;
    CHECK(!p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    rpc.msg_id = 554u;
    rpc.uid = 100u;
    CHECK(!p4_hosted_wifi_get_sta_protocol_response(&rpc, 99u, &protocol));
    return 1;
}

static int test_set_storage_ram(void)
{
    uint8_t bytes[64];
    const uint8_t ram[] = {0x08u, 0x01u}, accepted[] = {0x08u, 0x00u},
        refused[] = {0x08u, 0x82u, 0x40u};
    struct p4_hosted_rpc rpc;
    size_t written = 0;
    int32_t status = -1;

    CHECK(p4_hosted_wifi_set_storage_ram_request(0x51u, bytes, sizeof(bytes),
                                                 &written));
    CHECK(decode_request(bytes, written, 313u, 0x51u, ram, sizeof(ram)));
    /* Counter-probe: the flash value must never be what is sent. */
    CHECK(!decode_request(bytes, written, 313u, 0x51u,
                          (const uint8_t[]){0x08u, 0x00u}, 2u));
    CHECK(!p4_hosted_wifi_set_storage_ram_request(0u, bytes, sizeof(bytes),
                                                  &written));

    rpc.msg_type = P4_HOSTED_RPC_TYPE_RESPONSE;
    rpc.msg_id = 313u + 256u;
    rpc.uid = 0x51u;
    rpc.payload = accepted;
    rpc.payload_size = sizeof(accepted);
    CHECK(p4_hosted_wifi_status_response(&rpc, 313u, 0x51u, &status));
    CHECK(status == 0);
    rpc.payload = refused;
    rpc.payload_size = sizeof(refused);
    CHECK(p4_hosted_wifi_status_response(&rpc, 313u, 0x51u, &status));
    CHECK(status == 0x2002);
    rpc.uid = 0x52u;
    CHECK(!p4_hosted_wifi_status_response(&rpc, 313u, 0x51u, &status));

    CHECK(p4_hosted_wifi_set_ps_none_request(0x61u, bytes, sizeof(bytes),
                                             &written));
    CHECK(decode_request(bytes, written, 270u, 0x61u, accepted, sizeof(accepted)));
    /* Counter-probe: never modem sleep (1). */
    CHECK(!decode_request(bytes, written, 270u, 0x61u, ram, sizeof(ram)));
    rpc.msg_id = 270u + 256u;
    rpc.uid = 0x61u;
    rpc.payload = accepted;
    rpc.payload_size = sizeof(accepted);
    CHECK(p4_hosted_wifi_status_response(&rpc, 270u, 0x61u, &status));
    CHECK(status == 0);
    return 1;
}

static int test_bt_feature_control(void)
{
    uint8_t bytes[64];
    const uint8_t init[] = {0x08u, 0x01u, 0x10u, 0x01u},
        enable[] = {0x08u, 0x01u, 0x10u, 0x03u},
        disable[] = {0x08u, 0x01u, 0x10u, 0x04u},
        /* Rpc_Resp_FeatureControl echoes feature and command after resp. */
        ok_reply[] = {0x08u, 0x00u, 0x10u, 0x01u, 0x18u, 0x03u},
        fail_reply[] = {0x08u, 0x83u, 0x80u, 0x01u, 0x10u, 0x01u};
    struct p4_hosted_rpc rpc;
    size_t written = 0;
    int32_t status = -1;

    CHECK(p4_hosted_bt_feature_request(0x71u, P4_HOSTED_BT_COMMAND_INIT,
                                       bytes, sizeof(bytes), &written));
    CHECK(decode_request(bytes, written, 387u, 0x71u, init, sizeof(init)));
    CHECK(p4_hosted_bt_feature_request(0x72u, P4_HOSTED_BT_COMMAND_ENABLE,
                                       bytes, sizeof(bytes), &written));
    CHECK(decode_request(bytes, written, 387u, 0x72u, enable, sizeof(enable)));
    CHECK(p4_hosted_bt_feature_request(0x73u, P4_HOSTED_BT_COMMAND_DISABLE,
                                       bytes, sizeof(bytes), &written));
    CHECK(decode_request(bytes, written, 387u, 0x73u, disable,
                         sizeof(disable)));
    /* Counter-probes: deinit (2), feature-generic commands and zero uid. */
    CHECK(!p4_hosted_bt_feature_request(0x74u, 2u, bytes, sizeof(bytes),
                                        &written));
    CHECK(!p4_hosted_bt_feature_request(0x74u, 5u, bytes, sizeof(bytes),
                                        &written));
    CHECK(!p4_hosted_bt_feature_request(0u, P4_HOSTED_BT_COMMAND_INIT,
                                        bytes, sizeof(bytes), &written));

    rpc.msg_type = P4_HOSTED_RPC_TYPE_RESPONSE;
    rpc.msg_id = 643u;
    rpc.uid = 0x72u;
    rpc.payload = ok_reply;
    rpc.payload_size = sizeof(ok_reply);
    CHECK(p4_hosted_wifi_status_response(&rpc, 387u, 0x72u, &status));
    CHECK(status == 0);
    rpc.payload = fail_reply;
    rpc.payload_size = sizeof(fail_reply);
    CHECK(p4_hosted_wifi_status_response(&rpc, 387u, 0x72u, &status));
    CHECK(status == 0x4003);
    rpc.msg_id = 644u;
    CHECK(!p4_hosted_wifi_status_response(&rpc, 387u, 0x72u, &status));
    return 1;
}

int main(void)
{
    if (!test_set_storage_ram() ||
        !test_bt_feature_control() ||
        !test_legacy_sta_protocol_requests() ||
        !test_set_response_is_status_checked() ||
        !test_get_response_readback_fails_closed())
        return 1;
    puts("hosted wifi protocol profile: ok");
    return 0;
}
