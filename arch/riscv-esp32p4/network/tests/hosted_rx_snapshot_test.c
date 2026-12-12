/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <stdio.h>
#include <string.h>

#include "hosted_rx.h"

#if P4_HOSTED_OPEN_RX_STATUS_LENGTH_BYTES != 20u
#error "The combined RX register snapshot must cover five words"
#endif

struct fixture {
    uint32_t generation;
    uint32_t status;
    uint32_t length;
    uint32_t clear_mask;
    uint8_t frame[2048];
    size_t frame_size;
    unsigned snapshot_calls;
    unsigned word_calls;
    unsigned status_reads;
    unsigned length_reads;
    unsigned clear_calls;
    unsigned fifo_calls;
    unsigned inject_packet_on_ack;
    char order[32];
    size_t order_size;
};

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", \
                __FILE__, __LINE__, #condition); \
        return 0; \
    } \
} while (0)

static void record(struct fixture *fixture, char operation)
{
    if (fixture->order_size < sizeof(fixture->order))
        fixture->order[fixture->order_size++] = operation;
}

static int session_ok(void *context, uint32_t generation)
{
    const struct fixture *fixture = (const struct fixture *)context;
    return generation == fixture->generation;
}

static int budget_ok(void *context)
{
    (void)context;
    return 1;
}

static int read_word(void *context, uint32_t address, uint32_t *word)
{
    struct fixture *fixture = (struct fixture *)context;
    ++fixture->word_calls;
    if (address == P4_HOSTED_OPEN_INT_RAW) {
        ++fixture->status_reads;
        record(fixture, 'S');
        *word = fixture->status;
        return 1;
    }
    if (address == P4_HOSTED_OPEN_PACKET_LENGTH) {
        ++fixture->length_reads;
        record(fixture, 'L');
        *word = fixture->length;
        return 1;
    }
    return 0;
}

static int read_status_length(void *context, uint32_t *status,
                              uint32_t *length_counter)
{
    struct fixture *fixture = (struct fixture *)context;
    ++fixture->snapshot_calls;
    record(fixture, 'C');
    *status = fixture->status;
    *length_counter = fixture->length;
    return 1;
}

static int write_word(void *context, uint32_t address, uint32_t word)
{
    struct fixture *fixture = (struct fixture *)context;
    if (address != P4_HOSTED_OPEN_INT_CLEAR)
        return 0;
    ++fixture->clear_calls;
    fixture->clear_mask = word;
    record(fixture, 'A');
    if (fixture->inject_packet_on_ack) {
        fixture->inject_packet_on_ack = 0;
        fixture->length += (uint32_t)fixture->frame_size;
        fixture->status |= P4_HOSTED_OPEN_INT_PACKET;
    }
    fixture->status &= ~word;
    return 1;
}

static int read_fifo(void *context, const struct p4_hosted_fifo_plan *plan,
                     uint8_t *buffer)
{
    struct fixture *fixture = (struct fixture *)context;
    if (plan->logical_bytes != fixture->frame_size ||
        plan->bus_bytes < plan->logical_bytes ||
        plan->bus_bytes > sizeof(fixture->frame))
        return 0;
    ++fixture->fifo_calls;
    record(fixture, 'F');
    memset(buffer, 0, plan->bus_bytes);
    memcpy(buffer, fixture->frame, fixture->frame_size);
    return 1;
}

static int prepare(struct fixture *fixture, struct p4_hosted_rx *rx,
                   struct p4_hosted_fifo *fifo)
{
    uint8_t ethernet[14] = {0};
    struct p4_hosted_frame frame;

    memset(fixture, 0, sizeof(*fixture));
    memset(rx, 0, sizeof(*rx));
    memset(fifo, 0, sizeof(*fifo));
    fixture->generation = 7u;
    frame.interface_type = P4_HOSTED_STA;
    frame.interface_number = 0u;
    frame.flags = 0u;
    frame.throttle = 0u;
    frame.packet_type = 0u;
    frame.sequence = 0u;
    frame.payload = ethernet;
    frame.payload_size = sizeof(ethernet);
    frame.wire_size = 0u;
    if (!p4_hosted_encode(fixture->frame, sizeof(fixture->frame), 0u,
                          &frame, &fixture->frame_size))
        return 0;
    return p4_hosted_rx_start(rx, fixture->generation) &&
           p4_hosted_fifo_start(fifo, fixture->generation, 0u);
}

static int test_combined_snapshot_and_recheck(void)
{
    struct fixture fixture;
    struct p4_hosted_rx rx = {0};
    struct p4_hosted_fifo fifo = {0};
    struct p4_hosted_rx_result result = {0};
    uint8_t buffer[512];
    struct p4_hosted_rx_ops ops = {
        &fixture, session_ok, budget_ok, read_word, write_word, read_fifo,
        read_status_length
    };

    CHECK(prepare(&fixture, &rx, &fifo));
    /* A pre-publication length counter by itself is not enough to start a
     * FIFO transfer. Wait for the packet IRQ or a known software recheck. */
    fixture.length = (uint32_t)fixture.frame_size;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(fixture.snapshot_calls == 1u && fixture.fifo_calls == 0u);
    CHECK(result.frames == 0u && rx.recheck == 0u);

    fixture.status = P4_HOSTED_OPEN_INT_PACKET |
                     P4_HOSTED_OPEN_INT_START_THROTTLE;
    fixture.length = (uint32_t)fixture.frame_size;
    fixture.order_size = 0u;
    /* A packet arrives after the combined snapshot but before W1C. Its IRQ
     * is coalesced by the ACK; the length counter still records the frame. */
    fixture.inject_packet_on_ack = 1u;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(fixture.snapshot_calls == 2u);
    CHECK(fixture.word_calls == 0u);
    CHECK(fixture.clear_mask == (P4_HOSTED_OPEN_INT_PACKET |
                                 P4_HOSTED_OPEN_INT_START_THROTTLE));
    CHECK(fixture.order_size >= 3u &&
          memcmp(fixture.order, "CAF", 3u) == 0);
    CHECK(rx.throttled == 1u && rx.start_throttle_count == 1u);
    CHECK(result.throttled == 1u && result.start_throttle_events == 1u);
    CHECK(result.start_throttle_count == 1u);
    CHECK(result.frames == 1u && fifo.rx_consumed == fixture.frame_size);
    CHECK(rx.recheck == 1u && result.recheck_pending == 1u);
    CHECK(fixture.status == 0u);

    /* The coalesced packet has no remaining IRQ bit, but the next combined
     * snapshot sees its nonzero counter delta and drains it. */
    fixture.order_size = 0u;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(fixture.snapshot_calls == 3u && fixture.word_calls == 0u);
    CHECK(fixture.order_size >= 2u &&
          memcmp(fixture.order, "CF", 2u) == 0);
    CHECK(result.frames == 1u && fifo.rx_consumed == 2u * fixture.frame_size);
    CHECK(rx.recheck == 0u && result.recheck_pending == 0u);

    fixture.status = P4_HOSTED_OPEN_INT_STOP_THROTTLE;
    fixture.order_size = 0u;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(rx.throttled == 0u && rx.stop_throttle_count == 1u);
    CHECK(result.stop_throttle_events == 1u &&
          result.stop_throttle_count == 1u);
    CHECK(result.frames == 0u && fixture.fifo_calls == 2u);

    /* An ACK with no counter advance requests one more poll; an empty follow-
     * up observation clears the flag instead of leaving it permanently set. */
    fixture.status = P4_HOSTED_OPEN_INT_PACKET;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(rx.recheck == 1u && result.recheck_pending == 1u);
    CHECK(result.frames == 0u);
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(rx.recheck == 0u && result.recheck_pending == 0u);
    CHECK(fixture.word_calls == 0u && fixture.snapshot_calls == 6u);
    return 1;
}

static int test_legacy_word_order(void)
{
    struct fixture fixture;
    struct p4_hosted_rx rx = {0};
    struct p4_hosted_fifo fifo = {0};
    struct p4_hosted_rx_result result = {0};
    uint8_t buffer[512];
    /* Keep this full positional initializer warning-clean after appending the
     * optional callback to the public operations structure. */
    struct p4_hosted_rx_ops ops = {
        &fixture, session_ok, budget_ok, read_word, write_word, read_fifo, NULL
    };

    CHECK(prepare(&fixture, &rx, &fifo));
    fixture.status = P4_HOSTED_OPEN_INT_PACKET;
    fixture.length = (uint32_t)fixture.frame_size;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(fixture.snapshot_calls == 0u && fixture.word_calls == 2u);
    CHECK(fixture.order_size >= 4u &&
          memcmp(fixture.order, "SALF", 4u) == 0);
    CHECK(fixture.fifo_calls == 1u && fifo.rx_consumed == fixture.frame_size);
    CHECK(rx.recheck == 0u && result.recheck_pending == 0u);

    fixture.status = 0u;
    fixture.order_size = 0u;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(fixture.order_size == 1u && fixture.order[0] == 'S');
    CHECK(fixture.word_calls == 3u && fixture.length_reads == 1u);
    return 1;
}

static int test_invalid_snapshot_fails_closed(void)
{
    struct fixture fixture;
    struct p4_hosted_rx rx = {0};
    struct p4_hosted_fifo fifo = {0};
    struct p4_hosted_rx_result result = {0};
    uint8_t buffer[512];
    struct p4_hosted_rx_ops ops = {
        &fixture, session_ok, budget_ok, read_word, write_word, read_fifo,
        read_status_length
    };

    CHECK(prepare(&fixture, &rx, &fifo));
    fixture.length = UINT32_MAX;
    CHECK(!p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                             buffer, sizeof(buffer), &result));
    CHECK(result.error == P4_HOSTED_RX_REGISTER);
    CHECK(rx.poisoned == 1u && fifo.poisoned == 1u);
    CHECK(fixture.clear_calls == 0u && fixture.fifo_calls == 0u);

    memset(&rx, 0, sizeof(rx));
    memset(&fifo, 0, sizeof(fifo));
    memset(&result, 0, sizeof(result));
    CHECK(p4_hosted_rx_start(&rx, fixture.generation));
    CHECK(p4_hosted_fifo_start(&fifo, fixture.generation, 0u));
    fixture.status = UINT32_MAX;
    fixture.length = 0u;
    CHECK(!p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                             buffer, sizeof(buffer), &result));
    CHECK(result.error == P4_HOSTED_RX_REGISTER);
    CHECK(rx.poisoned == 1u && fifo.poisoned == 1u);
    CHECK(fixture.clear_calls == 0u && fixture.fifo_calls == 0u);
    return 1;
}

struct open_fixture {
    uint8_t wire[512];
    size_t wire_size;
    uint32_t statuses[2];
    unsigned interrupt_reads;
    unsigned length_reads;
    unsigned clear_calls;
    uint32_t clear_masks[2];
    uint8_t interrupt_enable;
    uint8_t block_low;
    uint8_t block_high;
};

static int open_read_byte(void *context, unsigned function, uint32_t address,
                          uint8_t *value)
{
    const struct open_fixture *fixture = (const struct open_fixture *)context;
    if (function != 0u || !value)
        return 0;
    if (address == 0x04u)
        *value = fixture->interrupt_enable;
    else if (address == 0x10u)
        *value = fixture->block_low;
    else if (address == 0x11u)
        *value = fixture->block_high;
    else
        return 0;
    return 1;
}

static int open_write_byte(void *context, unsigned function, uint32_t address,
                           uint8_t value)
{
    struct open_fixture *fixture = (struct open_fixture *)context;
    if (function == 1u && address == P4_HOSTED_OPEN_CONTROL_ADDRESS)
        return value == P4_HOSTED_OPEN_VALUE;
    if (function != 0u)
        return 0;
    if (address == 0x04u)
        fixture->interrupt_enable = value;
    else if (address == 0x10u)
        fixture->block_low = value;
    else if (address == 0x11u)
        fixture->block_high = value;
    else
        return 0;
    return 1;
}

static int open_read_word(void *context, uint32_t address, uint32_t *value)
{
    struct open_fixture *fixture = (struct open_fixture *)context;
    if (!value)
        return 0;
    if (address == P4_HOSTED_OPEN_INT_RAW) {
        if (fixture->interrupt_reads >= 2u)
            return 0;
        *value = fixture->statuses[fixture->interrupt_reads++];
        return 1;
    }
    if (address == P4_HOSTED_OPEN_PACKET_LENGTH) {
        *value = fixture->length_reads++ == 0u ? 0u :
                 (uint32_t)fixture->wire_size;
        return 1;
    }
    return 0;
}

static int open_write_word(void *context, uint32_t address, uint32_t value)
{
    struct open_fixture *fixture = (struct open_fixture *)context;
    if (address != P4_HOSTED_OPEN_INT_CLEAR ||
        fixture->clear_calls >= 2u)
        return 0;
    fixture->clear_masks[fixture->clear_calls++] = value;
    return 1;
}

static int open_read_fifo(void *context,
                          const struct p4_hosted_fifo_plan *plan,
                          uint8_t *buffer)
{
    const struct open_fixture *fixture = (const struct open_fixture *)context;
    if (!plan || !buffer || plan->logical_bytes != fixture->wire_size ||
        plan->bus_bytes > sizeof(fixture->wire))
        return 0;
    memset(buffer, 0, plan->bus_bytes);
    memcpy(buffer, fixture->wire, fixture->wire_size);
    return 1;
}

static int open_budget_ok(void *context)
{
    (void)context;
    return 1;
}

static void open_yield(void *context)
{
    (void)context;
}

static int test_open_throttle_handoff(void)
{
    static const uint8_t init_payload[] = {
        P4_HOSTED_INIT_EVENT_TYPE, 6u,
        P4_HOSTED_INIT_TAG_CAPABILITIES, 1u,
        P4_HOSTED_INIT_CAP_WLAN_SDIO,
        P4_HOSTED_INIT_TAG_CHIP_ID, 1u, P4_HOSTED_INIT_CHIP_ESP32C6
    };
    struct open_fixture fixture = {0};
    struct p4_hosted_open_ops open_ops = {0};
    struct p4_hosted_open_result opened = {0};
    struct p4_hosted_rx rx = {0};
    struct p4_hosted_rx_result result = {0};
    struct p4_hosted_frame frame = {0};
    uint8_t buffer[4096];
    const uint32_t generation = 19u;

    frame.interface_type = P4_HOSTED_PRIVATE;
    frame.interface_number = 0u;
    frame.flags = 0u;
    frame.throttle = 0u;
    frame.packet_type = UINT8_C(0x33);
    frame.sequence = 0u;
    frame.payload = init_payload;
    frame.payload_size = sizeof(init_payload);
    CHECK(p4_hosted_encode(fixture.wire, sizeof(fixture.wire), 0u,
                           &frame, &fixture.wire_size));

    /* A START_THROTTLE arrives and is ACKed before the INIT packet IRQ. */
    fixture.statuses[0] = P4_HOSTED_OPEN_INT_START_THROTTLE;
    fixture.statuses[1] = P4_HOSTED_OPEN_INT_PACKET;
    open_ops.context = &fixture;
    open_ops.read_byte = open_read_byte;
    open_ops.write_byte = open_write_byte;
    open_ops.read_word = open_read_word;
    open_ops.write_word = open_write_word;
    open_ops.read_fifo = open_read_fifo;
    open_ops.budget_ok = open_budget_ok;
    open_ops.yield = open_yield;

    if (!p4_hosted_open_receive_init_preserve(&open_ops, generation, buffer,
                                              sizeof(buffer), &opened)) {
        fprintf(stderr, "OPEN gate failed: stage=%u error=%u polls=%u raw=%08x logical=%u\n",
                (unsigned)opened.stage, (unsigned)opened.error, opened.polls,
                opened.raw_interrupt, opened.logical_bytes);
        return 0;
    }
    CHECK(opened.gate_ok == 1u && opened.polls == 2u);
    CHECK(fixture.clear_calls == 2u);
    CHECK(fixture.clear_masks[0] == P4_HOSTED_OPEN_INT_START_THROTTLE);
    CHECK(fixture.clear_masks[1] == P4_HOSTED_OPEN_INT_PACKET);
    CHECK(opened.throttled == 1u && opened.start_throttle_count == 1u &&
          opened.stop_throttle_count == 0u);

    CHECK(!p4_hosted_rx_take_open(&rx, &opened, generation + 1u, buffer,
                                  sizeof(buffer), &result));
    CHECK(rx.initialized == 0u && opened.suffix_taken == 0u &&
          result.start_throttle_count == 0u && result.throttled == 0u);
    CHECK(p4_hosted_rx_take_open(&rx, &opened, generation, buffer,
                                 sizeof(buffer), &result));
    CHECK(rx.throttled == 1u && rx.start_throttle_count == 1u &&
          rx.stop_throttle_count == 0u);
    CHECK(result.throttled == 1u && result.start_throttle_count == 1u &&
          result.stop_throttle_count == 0u);
    CHECK(result.start_throttle_events == 1u &&
          result.stop_throttle_events == 0u);
    return 1;
}

/* HCI/0 frames go to their own queue, packed back to back as the C6 sends
 * them. More than the queue holds, or an unknown H4 type, is dropped and
 * counted; the transport and the Ethernet frame in the same batch survive. */
static int test_hci_batch(void)
{
    struct fixture fixture;
    struct p4_hosted_rx rx = {0};
    struct p4_hosted_fifo fifo = {0};
    struct p4_hosted_rx_result result = {0};
    uint8_t buffer[2048];
    uint8_t event[4] = {P4_HOSTED_H4_EVENT, 0x0e, 0x01, 0x00};
    uint8_t bogus[2] = {0x09, 0x00};
    uint8_t out[P4_HOSTED_HCI_PACKET_MAX];
    struct p4_hosted_frame frame;
    size_t written, out_size = 0u;
    unsigned index;
    struct p4_hosted_rx_ops ops = {
        &fixture, session_ok, budget_ok, read_word, write_word, read_fifo,
        read_status_length
    };

    CHECK(prepare(&fixture, &rx, &fifo));
    for (index = 0u; index < 41u; ++index) {
        memset(&frame, 0, sizeof(frame));
        frame.interface_type = P4_HOSTED_HCI;
        event[3] = (uint8_t)index;
        frame.payload = index == 40u ? bogus : event;
        frame.payload_size = index == 40u ? sizeof(bogus) : sizeof(event);
        CHECK(p4_hosted_encode(fixture.frame + fixture.frame_size,
                               sizeof(fixture.frame) - fixture.frame_size, 0u,
                               &frame, &written));
        fixture.frame_size += written;
    }
    fixture.status = P4_HOSTED_OPEN_INT_PACKET;
    fixture.length = (uint32_t)fixture.frame_size;
    CHECK(p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                            buffer, sizeof(buffer), &result));
    CHECK(result.error == P4_HOSTED_RX_OK && rx.poisoned == 0u);
    CHECK(result.frames == 1u && rx.frames.count == 1u);
    CHECK(result.hci_packets == P4_HOSTED_HCI_QUEUE_CAPACITY);
    CHECK(result.hci_dropped == 41u - P4_HOSTED_HCI_QUEUE_CAPACITY);
    CHECK(rx.hci.dropped_full == 40u - P4_HOSTED_HCI_QUEUE_CAPACITY);
    CHECK(rx.hci.dropped_invalid == 1u);
    CHECK(p4_hosted_hci_pop(&rx.hci, out, sizeof(out), &out_size));
    CHECK(out_size == sizeof(event) && out[0] == P4_HOSTED_H4_EVENT &&
          out[3] == 0u);
    CHECK(p4_hosted_hci_pop(&rx.hci, out, sizeof(out), &out_size));
    CHECK(out[3] == 1u && rx.hci.count == P4_HOSTED_HCI_QUEUE_CAPACITY - 2u);
    /* Too small an output keeps the packet queued. */
    CHECK(!p4_hosted_hci_pop(&rx.hci, out, 3u, &out_size));
    CHECK(rx.hci.count == P4_HOSTED_HCI_QUEUE_CAPACITY - 2u);

    /* An HCI frame on another interface number is a protocol error. */
    CHECK(prepare(&fixture, &rx, &fifo));
    memset(&frame, 0, sizeof(frame));
    frame.interface_type = P4_HOSTED_HCI;
    frame.interface_number = 1u;
    frame.payload = event;
    frame.payload_size = sizeof(event);
    CHECK(p4_hosted_encode(fixture.frame, sizeof(fixture.frame), 0u,
                           &frame, &fixture.frame_size));
    fixture.status = P4_HOSTED_OPEN_INT_PACKET;
    fixture.length = (uint32_t)fixture.frame_size;
    CHECK(!p4_hosted_rx_poll(&rx, &fifo, fixture.generation, &ops, 0u,
                             buffer, sizeof(buffer), &result));
    CHECK(result.error == P4_HOSTED_RX_PROTOCOL);
    return 1;
}

int main(void)
{
    if (!test_combined_snapshot_and_recheck() || !test_legacy_word_order() ||
        !test_invalid_snapshot_fails_closed() ||
        !test_open_throttle_handoff() || !test_hci_batch())
        return 1;
    puts("hosted_rx_snapshot_test: ok");
    return 0;
}
