/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <stdio.h>
#include <string.h>

#include "hosted_open.h"
#include "hosted_owner.h"
#include "hosted_pending.h"
#include "hosted_rpc.h"
#include "hosted_serial.h"
#include "hosted_scan.h"
#include "hosted_wire.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", \
                __FILE__, __LINE__, #condition); \
        return 0; \
    } \
} while (0)

#define TEST_GENERATION 71u
#define TEST_REQUEST_ID 294u
#define TEST_RESPONSE_ID (TEST_REQUEST_ID + 256u)
#define TEST_REPLY_AFTER_FRAMES 501u
#define TEST_PACKET_BUFFER_SIZE 512u

enum rx_mode {
    RX_IDLE = 0,
    RX_REPLY_AFTER_FRAMES,
    RX_FRAMES_ONLY
};

struct fixture {
    struct p4_hosted_owner owner;
    struct p4_hosted_fifo fifo;
    struct p4_hosted_owner_ops owner_ops;
    struct p4_hosted_rx_ops rx_ops;
    struct p4_hosted_tx_ops tx_ops;
    struct p4_hosted_owner_result result;
    uint8_t request[P4_HOSTED_PENDING_MAX_REQUEST_SIZE];
    size_t request_size;
    uint8_t packet[TEST_PACKET_BUFFER_SIZE];
    size_t packet_size;
    uint32_t generation;
    uint32_t uid;
    uint32_t clock_us;
    uint32_t clock_step;
    uint32_t rx_time_step;
    uint32_t rx_total;
    unsigned rx_polls;
    unsigned frames_before_reply;
    unsigned frames_queued;
    unsigned frames_dispatched;
    unsigned tx_writes;
    unsigned acquire_calls;
    unsigned release_calls;
    unsigned waits;
    unsigned busy_after_submit;
    enum rx_mode mode;
};

static int build_sta_packet(struct fixture *f)
{
    const uint8_t ethernet[14] = {
        0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u,
        0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x02u,
        0x08u, 0x00u
    };
    struct p4_hosted_frame frame;

    frame.interface_type = P4_HOSTED_STA;
    frame.interface_number = 0u;
    frame.flags = 0u;
    frame.throttle = 0u;
    frame.packet_type = 0u;
    frame.sequence = 0u;
    frame.payload = ethernet;
    frame.payload_size = sizeof(ethernet);
    frame.wire_size = 0u;
    return p4_hosted_encode(f->packet, sizeof(f->packet), 0u, &frame,
                            &f->packet_size);
}

static int build_response_packet(struct fixture *f)
{
    const uint8_t body[] = {
        0x12u, 0x08u, 0x0au, 0x06u,
        0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u
    };
    uint8_t rpc_bytes[64];
    uint8_t serial_bytes[128];
    struct p4_hosted_rpc rpc;
    struct hosted_serial_message serial;
    struct p4_hosted_frame frame;
    size_t rpc_size = 0u, serial_size = 0u;

    rpc.msg_type = P4_HOSTED_RPC_TYPE_RESPONSE;
    rpc.msg_id = TEST_RESPONSE_ID;
    rpc.uid = f->uid;
    rpc.payload = body;
    rpc.payload_size = sizeof(body);
    if (!p4_hosted_rpc_encode(rpc_bytes, sizeof(rpc_bytes), &rpc, &rpc_size))
        return 0;

    serial.endpoint = HOSTED_SERIAL_ENDPOINT_RPCRSP;
    serial.protobuf = rpc_bytes;
    serial.protobuf_size = rpc_size;
    serial.wire_size = 0u;
    if (!hosted_serial_encode(serial_bytes, sizeof(serial_bytes), &serial,
                              &serial_size))
        return 0;

    frame.interface_type = P4_HOSTED_SERIAL;
    frame.interface_number = 0u;
    frame.flags = 0u;
    frame.throttle = 0u;
    frame.packet_type = 0u;
    frame.sequence = 0u;
    frame.payload = serial_bytes;
    frame.payload_size = serial_size;
    frame.wire_size = 0u;
    return p4_hosted_encode(f->packet, sizeof(f->packet), 0u, &frame,
                            &f->packet_size);
}

static int queue_next_packet(struct fixture *f)
{
    if (f->mode == RX_IDLE)
        return 0;
    if (f->frames_queued < f->frames_before_reply) {
        if (!build_sta_packet(f))
            return -1;
        ++f->frames_queued;
        return 1;
    }
    if (f->mode == RX_REPLY_AFTER_FRAMES &&
        f->frames_queued == f->frames_before_reply) {
        if (!build_response_packet(f))
            return -1;
        ++f->frames_queued;
        return 1;
    }
    return 0;
}

static int read_status_length(void *context, uint32_t *status,
                              uint32_t *counter)
{
    struct fixture *f = context;
    int queued;

    if (!status || !counter)
        return 0;
    ++f->rx_polls;
    f->clock_us += f->rx_time_step;
    queued = queue_next_packet(f);
    if (queued < 0)
        return 0;
    *status = queued ? P4_HOSTED_OPEN_INT_PACKET : 0u;
    if (queued)
        f->rx_total = (f->rx_total + (uint32_t)f->packet_size) &
                      P4_HOSTED_RX_MASK;
    *counter = f->rx_total;
    return 1;
}

static int read_word(void *context, uint32_t address, uint32_t *value)
{
    (void)context;
    (void)address;
    if (!value)
        return 0;
    *value = 0u;
    return 1;
}

static int write_word(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    return address == P4_HOSTED_OPEN_INT_CLEAR &&
           value == P4_HOSTED_OPEN_INT_PACKET;
}

static int read_fifo(void *context, const struct p4_hosted_fifo_plan *plan,
                     uint8_t *buffer)
{
    struct fixture *f = context;

    if (!plan || !buffer || plan->bus_bytes != TEST_PACKET_BUFFER_SIZE ||
        plan->logical_bytes != f->packet_size ||
        f->packet_size > sizeof(f->packet))
        return 0;
    memset(buffer, 0, plan->bus_bytes);
    memcpy(buffer, f->packet, f->packet_size);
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

static int read_tx_token(void *context, uint32_t address, uint32_t *value)
{
    (void)context;
    if (address != P4_HOSTED_TX_TOKEN_ADDRESS || !value)
        return 0;
    *value = UINT32_C(1) << 16;
    return 1;
}

static int write_tx_fifo(void *context, const struct p4_hosted_fifo_plan *plan,
                         const uint8_t *buffer,
                         struct p4_hosted_tx_completion *completion)
{
    struct fixture *f = context;
    struct p4_hosted_frame frame;
    struct hosted_serial_message serial;
    struct p4_hosted_rpc rpc;

    if (!plan || !buffer || !completion || plan->credits != 1u ||
        plan->bus_bytes != TEST_PACKET_BUFFER_SIZE ||
        !p4_hosted_decode(buffer, plan->logical_bytes, 0u, &frame) ||
        frame.interface_type != P4_HOSTED_SERIAL ||
        !hosted_serial_decode(frame.payload, frame.payload_size, &serial) ||
        serial.endpoint != HOSTED_SERIAL_ENDPOINT_RPCRSP ||
        !p4_hosted_rpc_decode(serial.protobuf, serial.protobuf_size, &rpc) ||
        rpc.msg_type != P4_HOSTED_RPC_TYPE_REQUEST ||
        rpc.msg_id != TEST_REQUEST_ID || rpc.uid != f->uid)
        return 0;

    ++f->tx_writes;
    completion->started = 1u;
    completion->success = 1u;
    completion->completed_bytes = plan->bus_bytes;
    return 1;
}

static int acquire(void *context, uint32_t remaining_us)
{
    struct fixture *f = context;
    if (remaining_us == 0u)
        return -1;
    ++f->acquire_calls;
    if (f->busy_after_submit && f->tx_writes != 0u)
        return 0;
    return 1;
}

static void release(void *context)
{
    struct fixture *f = context;
    ++f->release_calls;
}

static uint32_t now_us(void *context)
{
    struct fixture *f = context;
    f->clock_us += f->clock_step;
    return f->clock_us;
}

static void wait(void *context)
{
    struct fixture *f = context;
    ++f->waits;
}

static int set_budget(void *context, uint32_t slice_us)
{
    (void)context;
    return slice_us != 0u;
}

static int stopping(void *context)
{
    (void)context;
    return 0;
}

static int dispatch_frame(void *context, const uint8_t *bytes, size_t size)
{
    struct fixture *f = context;
    if (!bytes || size != 14u)
        return 0;
    ++f->frames_dispatched;
    return 1;
}

static void configure_ops(struct fixture *f)
{
    memset(&f->owner_ops, 0, sizeof(f->owner_ops));
    memset(&f->rx_ops, 0, sizeof(f->rx_ops));
    memset(&f->tx_ops, 0, sizeof(f->tx_ops));

    f->rx_ops.context = f;
    f->rx_ops.session_ok = session_ok;
    f->rx_ops.budget_ok = budget_ok;
    f->rx_ops.read_word = read_word;
    f->rx_ops.write_word = write_word;
    f->rx_ops.read_fifo = read_fifo;
    f->rx_ops.read_status_length = read_status_length;

    f->tx_ops.context = f;
    f->tx_ops.read_word = read_tx_token;
    f->tx_ops.write_fifo = write_tx_fifo;
    f->tx_ops.session_ok = session_ok;
    f->tx_ops.budget_ok = budget_ok;
    f->tx_ops.yield = wait;

    f->owner_ops.context = f;
    f->owner_ops.acquire = acquire;
    f->owner_ops.release = release;
    f->owner_ops.now_us = now_us;
    f->owner_ops.wait = wait;
    f->owner_ops.set_budget = set_budget;
    f->owner_ops.stopping = stopping;
    f->owner_ops.dispatch_frame = dispatch_frame;
    f->owner_ops.rx = &f->rx_ops;
    f->owner_ops.tx = &f->tx_ops;
}

static int setup(struct fixture *f, enum rx_mode mode,
                 unsigned frames_before_reply, uint32_t clock_step,
                 unsigned busy_after_submit)
{
    memset(f, 0, sizeof(*f));
    f->generation = TEST_GENERATION;
    f->mode = mode;
    f->frames_before_reply = frames_before_reply;
    f->clock_step = clock_step;
    f->busy_after_submit = busy_after_submit;
    configure_ops(f);

    if (!p4_hosted_fifo_start(&f->fifo, f->generation, 20u) ||
        !p4_hosted_rx_start(&f->owner.rx, f->generation) ||
        !p4_hosted_owner_ids_init(&f->owner, f->generation, 0u) ||
        !p4_hosted_request_ids_reserve(&f->owner.ids, f->generation,
                                       TEST_REQUEST_ID, &f->uid) ||
        !p4_hosted_sta_ap_info_request(f->uid, f->request,
            sizeof(f->request), &f->request_size))
        return 0;
    return 1;
}

static int exchange(struct fixture *f)
{
    return p4_hosted_owner_exchange(&f->owner, &f->fifo, &f->owner_ops,
        f->generation, 0u, f->request, f->request_size,
        UINT32_C(3000000), &f->result);
}

static int test_more_than_500_productive_frames(void)
{
    static struct fixture f;
    struct p4_hosted_rpc reply;
    struct p4_hosted_sta_ap_info ap_info;

    CHECK(setup(&f, RX_REPLY_AFTER_FRAMES, TEST_REPLY_AFTER_FRAMES, 1u, 0u));
    CHECK(exchange(&f));
    CHECK(f.result.error == P4_HOSTED_OWNER_OK);
    CHECK(f.result.submitted == 1u && f.result.matched == 1u);
    CHECK(f.result.request_id == TEST_REQUEST_ID && f.result.uid == f.uid);
    CHECK(f.result.frames == TEST_REPLY_AFTER_FRAMES);
    CHECK(f.frames_dispatched == TEST_REPLY_AFTER_FRAMES);
    CHECK(f.rx_polls == TEST_REPLY_AFTER_FRAMES + 1u);
    CHECK(f.tx_writes == 1u);
    reply.msg_type = f.owner.reply.msg_type;
    reply.msg_id = f.owner.reply.msg_id;
    reply.uid = f.owner.reply.uid;
    reply.payload = f.owner.reply.payload;
    reply.payload_size = f.owner.reply.payload_size;
    CHECK(p4_hosted_sta_ap_info_response(&reply, f.uid, &ap_info));
    CHECK(ap_info.status == 0 && ap_info.ap.primary == 0u);
    return 1;
}

static int test_stalled_clock_fails_closed(void)
{
    static struct fixture f;

    CHECK(setup(&f, RX_FRAMES_ONLY, 1000u, 0u, 0u));
    CHECK(!exchange(&f));
    CHECK(f.result.error == P4_HOSTED_OWNER_TIMEOUT);
    CHECK(f.result.submitted == 1u && f.result.matched == 0u);
    CHECK(f.result.frames == P4_HOSTED_OWNER_MAX_POLLS - 1u);
    CHECK(f.frames_dispatched == P4_HOSTED_OWNER_MAX_POLLS - 1u);
    CHECK(f.rx_polls == P4_HOSTED_OWNER_MAX_POLLS - 1u);
    return 1;
}

static int test_absolute_deadline_with_productive_stream(void)
{
    static struct fixture f;

    CHECK(setup(&f, RX_FRAMES_ONLY, 10000u, 0u, 0u));
    f.rx_time_step = 5000u;
    CHECK(!exchange(&f));
    CHECK(f.result.error == P4_HOSTED_OWNER_TIMEOUT);
    CHECK(f.result.submitted == 1u && f.result.matched == 0u);
    CHECK(f.result.elapsed_us >= UINT32_C(3000000));
    CHECK(f.result.frames > P4_HOSTED_OWNER_MAX_POLLS);
    CHECK(f.frames_dispatched > P4_HOSTED_OWNER_MAX_POLLS);
    CHECK(f.rx_polls > P4_HOSTED_OWNER_MAX_POLLS);
    return 1;
}

static int test_idle_retry_cap_remains(void)
{
    static struct fixture f;

    CHECK(setup(&f, RX_IDLE, 0u, 1u, 0u));
    CHECK(!exchange(&f));
    CHECK(f.result.error == P4_HOSTED_OWNER_TIMEOUT);
    CHECK(f.result.submitted == 1u && f.result.matched == 0u);
    CHECK(f.rx_polls == P4_HOSTED_OWNER_MAX_POLLS - 1u);
    return 1;
}

static int test_busy_acquire_retry_cap_remains(void)
{
    static struct fixture f;

    CHECK(setup(&f, RX_IDLE, 0u, 1u, 1u));
    CHECK(!exchange(&f));
    CHECK(f.result.error == P4_HOSTED_OWNER_TIMEOUT);
    CHECK(f.result.submitted == 1u && f.tx_writes == 1u);
    CHECK(f.acquire_calls == P4_HOSTED_OWNER_MAX_POLLS);
    CHECK(f.rx_polls == 0u);
    return 1;
}

int main(void)
{
    if (!test_more_than_500_productive_frames() ||
        !test_stalled_clock_fails_closed() ||
        !test_absolute_deadline_with_productive_stream() ||
        !test_idle_retry_cap_remains() ||
        !test_busy_acquire_retry_cap_remains())
        return 1;
    puts("hosted owner productive poll watchdog: ok");
    return 0;
}
