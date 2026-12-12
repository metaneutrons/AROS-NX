/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <stdio.h>
#include <string.h>

#include "hosted_pending.h"
#include "hosted_rpc.h"
#include "hosted_serial.h"
#include "hosted_wifi.h"
#include "hosted_wire.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", \
                __FILE__, __LINE__, #condition); \
        return 0; \
    } \
} while (0)

struct fixture {
    uint32_t generation;
    unsigned writes;
    uint32_t observed_id;
    uint32_t observed_uid;
    size_t observed_body_size;
    uint8_t observed_body[8];
};

static int read_token(void *context, uint32_t address, uint32_t *value)
{
    (void)context;
    if (address != P4_HOSTED_TX_TOKEN_ADDRESS || !value)
        return 0;
    *value = UINT32_C(1) << 16;
    return 1;
}

static int write_fifo(void *context, const struct p4_hosted_fifo_plan *plan,
                      const uint8_t *buffer,
                      struct p4_hosted_tx_completion *completion)
{
    struct fixture *f = context;
    struct p4_hosted_frame frame;
    struct hosted_serial_message serial;
    struct p4_hosted_rpc rpc;

    if (!plan || !buffer || !completion || plan->credits != 1u ||
        plan->bus_bytes != 512u ||
        !p4_hosted_decode(buffer, plan->logical_bytes, 0u, &frame) ||
        frame.interface_type != P4_HOSTED_SERIAL ||
        frame.interface_number != 0u || frame.flags != 0u ||
        frame.throttle != 0u || frame.packet_type != 0u ||
        frame.sequence != 0u ||
        !hosted_serial_decode(frame.payload, frame.payload_size, &serial) ||
        serial.endpoint != HOSTED_SERIAL_ENDPOINT_RPCRSP ||
        !p4_hosted_rpc_decode(serial.protobuf, serial.protobuf_size, &rpc) ||
        rpc.msg_type != P4_HOSTED_RPC_TYPE_REQUEST ||
        (rpc.msg_id != 297u && rpc.msg_id != 298u) ||
        rpc.payload_size > sizeof(f->observed_body))
        return 0;

    ++f->writes;
    f->observed_id = rpc.msg_id;
    f->observed_uid = rpc.uid;
    f->observed_body_size = rpc.payload_size;
    if (rpc.payload_size)
        memcpy(f->observed_body, rpc.payload, rpc.payload_size);
    completion->started = 1u;
    completion->success = 1u;
    completion->completed_bytes = plan->bus_bytes;
    return 1;
}

static int session_ok(void *context, uint32_t generation)
{
    const struct fixture *f = context;
    return generation == f->generation;
}

static int budget_ok(void *context)
{
    (void)context;
    return 1;
}

static void yield_once(void *context)
{
    (void)context;
}

static int run_pending_round_trip(uint32_t request_id)
{
    const uint32_t generation = 71u;
    struct fixture f = {0};
    struct p4_hosted_tx_ops tx_ops;
    struct p4_hosted_fifo fifo = {0};
    struct p4_hosted_request_ids ids = {0};
    struct p4_hosted_pending_result result;
    struct p4_hosted_inbox_item response = {0};
    uint8_t request[64] = {0}, txbuffer[512] = {0};
    uint8_t expected_set_body[] = {0x10u, 0x07u};
    size_t request_size = 0u;
    uint32_t uid = 0u;

    f.generation = generation;
    memset(&tx_ops, 0, sizeof(tx_ops));
    tx_ops.context = &f;
    tx_ops.read_word = read_token;
    tx_ops.write_fifo = write_fifo;
    tx_ops.session_ok = session_ok;
    tx_ops.budget_ok = budget_ok;
    tx_ops.yield = yield_once;

    CHECK(p4_hosted_fifo_start(&fifo, generation, 20u));
    CHECK(p4_hosted_request_ids_init(&ids, generation));
    CHECK(p4_hosted_request_ids_reserve(&ids, generation, request_id, &uid));
    if (request_id == 297u)
        CHECK(p4_hosted_wifi_set_sta_protocol_request(uid, request,
              sizeof(request), &request_size));
    else
        CHECK(p4_hosted_wifi_get_sta_protocol_request(uid, request,
              sizeof(request), &request_size));

    CHECK(p4_hosted_pending_submit(&fifo, &ids, generation, &tx_ops, 0u,
          request, request_size, txbuffer, sizeof(txbuffer), &result));
    CHECK(result.error == P4_HOSTED_PENDING_ERROR_NONE);
    CHECK(result.submitted == 1u && result.request_id == request_id &&
          result.uid == uid && f.writes == 1u);
    CHECK(f.observed_id == request_id && f.observed_uid == uid);
    if (request_id == 297u) {
        CHECK(f.observed_body_size == sizeof(expected_set_body));
        CHECK(memcmp(f.observed_body, expected_set_body,
                    sizeof(expected_set_body)) == 0);
    } else {
        CHECK(f.observed_body_size == 0u);
    }

    response.msg_type = P4_HOSTED_RPC_TYPE_RESPONSE;
    response.msg_id = request_id + 256u;
    response.uid = uid;
    CHECK(p4_hosted_pending_correlate(&ids, generation, &response) ==
          P4_HOSTED_PENDING_CORRELATION_MATCHED);
    CHECK(ids.active_uid == 0u && ids.active_request_id == 0u);
    return 1;
}

int main(void)
{
    if (!run_pending_round_trip(297u) || !run_pending_round_trip(298u))
        return 1;
    puts("hosted wifi pending set/get: ok");
    return 0;
}
