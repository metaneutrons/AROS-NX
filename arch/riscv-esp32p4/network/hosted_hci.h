#ifndef P4_HOSTED_HCI_H
#define P4_HOSTED_HCI_H

/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */

#include <stddef.h>
#include <stdint.h>

/* Bluetooth HCI packets that the C6 sends on interface HCI/0. The C6 puts the
 * H4 packet type in the first payload byte and the HCI packet after it; the
 * hosted header carries no packet type in this direction.
 *
 * The SDIO stream packs frames without padding, so one 4 KiB read can carry
 * many short HCI packets (advertising reports). This queue therefore holds
 * more, smaller entries than the Ethernet frame queue, and a full queue or an
 * oversized packet drops that packet and counts it instead of failing the
 * transport: Wi-Fi must not die because nobody reads Bluetooth. */
#define P4_HOSTED_HCI_QUEUE_CAPACITY 32u
#define P4_HOSTED_HCI_PACKET_MIN 2u
#define P4_HOSTED_HCI_PACKET_MAX 1028u

#define P4_HOSTED_H4_COMMAND 0x01u
#define P4_HOSTED_H4_ACL 0x02u
#define P4_HOSTED_H4_SCO 0x03u
#define P4_HOSTED_H4_EVENT 0x04u
#define P4_HOSTED_H4_ISO 0x05u

struct p4_hosted_hci_packet {
    size_t size;
    uint8_t bytes[P4_HOSTED_HCI_PACKET_MAX];
};

/* Caller-owned ring, serialized by the RX owner like the other RX queues. */
struct p4_hosted_hci_queue {
    struct p4_hosted_hci_packet items[P4_HOSTED_HCI_QUEUE_CAPACITY];
    size_t head;
    size_t count;
    uint32_t dropped_full;
    uint32_t dropped_invalid;
};

/* Wipe all entries and counters. */
void p4_hosted_hci_reset(struct p4_hosted_hci_queue *queue);

/* Copy one H4 packet (type byte first). Returns 1 when queued, 0 when it was
 * dropped and counted. Never fails the caller's transport. */
int p4_hosted_hci_push(struct p4_hosted_hci_queue *queue,
                       const uint8_t *bytes, size_t size);

/* Copy the oldest packet to out, publish its size and wipe the slot. Returns
 * 1 on success, 0 when the queue is empty or out is too small (the packet then
 * stays queued). */
int p4_hosted_hci_pop(struct p4_hosted_hci_queue *queue, uint8_t *out,
                      size_t capacity, size_t *out_size);

#endif
