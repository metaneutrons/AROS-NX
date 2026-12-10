/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include "hosted_hci.h"

static void wipe_bytes(void *memory, size_t size)
{
    volatile uint8_t *bytes = (volatile uint8_t *)memory;
    size_t index;

    for (index = 0u; index < size; ++index)
        bytes[index] = 0u;
}

static void copy_bytes(void *destination, const void *source, size_t size)
{
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    size_t index;

    for (index = 0u; index < size; ++index)
        out[index] = in[index];
}

static int queue_sane(const struct p4_hosted_hci_queue *queue)
{
    return queue && queue->head < P4_HOSTED_HCI_QUEUE_CAPACITY &&
           queue->count <= P4_HOSTED_HCI_QUEUE_CAPACITY;
}

static int h4_type_known(uint8_t type)
{
    return type == P4_HOSTED_H4_ACL || type == P4_HOSTED_H4_SCO ||
           type == P4_HOSTED_H4_EVENT || type == P4_HOSTED_H4_ISO;
}

void p4_hosted_hci_reset(struct p4_hosted_hci_queue *queue)
{
    if (queue)
        wipe_bytes(queue, sizeof(*queue));
}

int p4_hosted_hci_push(struct p4_hosted_hci_queue *queue,
                       const uint8_t *bytes, size_t size)
{
    struct p4_hosted_hci_packet *item;
    size_t tail;

    if (!queue_sane(queue))
        return 0;
    if (!bytes || size < P4_HOSTED_HCI_PACKET_MIN ||
        size > P4_HOSTED_HCI_PACKET_MAX || !h4_type_known(bytes[0])) {
        ++queue->dropped_invalid;
        return 0;
    }
    if (queue->count == P4_HOSTED_HCI_QUEUE_CAPACITY) {
        ++queue->dropped_full;
        return 0;
    }
    tail = queue->head + queue->count;
    if (tail >= P4_HOSTED_HCI_QUEUE_CAPACITY)
        tail -= P4_HOSTED_HCI_QUEUE_CAPACITY;
    item = &queue->items[tail];
    item->size = size;
    copy_bytes(item->bytes, bytes, size);
    ++queue->count;
    return 1;
}

int p4_hosted_hci_pop(struct p4_hosted_hci_queue *queue, uint8_t *out,
                      size_t capacity, size_t *out_size)
{
    struct p4_hosted_hci_packet *item;

    if (!queue_sane(queue) || !out || !out_size || queue->count == 0u)
        return 0;
    item = &queue->items[queue->head];
    if (item->size < P4_HOSTED_HCI_PACKET_MIN ||
        item->size > P4_HOSTED_HCI_PACKET_MAX || capacity < item->size)
        return 0;
    copy_bytes(out, item->bytes, item->size);
    *out_size = item->size;
    wipe_bytes(item, sizeof(*item));
    if (++queue->head == P4_HOSTED_HCI_QUEUE_CAPACITY)
        queue->head = 0u;
    --queue->count;
    return 1;
}
