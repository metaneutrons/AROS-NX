/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_ATTEMPT_POLICY_H
#define P4_WIFI_ATTEMPT_POLICY_H

#include "hosted_link.h"

/* Attempt attribution without C6 attempt identity.
 *
 * C6 station events carry UID zero. What orders them is the single event
 * queue: the peer posts and forwards them in order, and it starts a
 * connection only on the host's CONNECT RPC (esp_wifi_connect is called
 * from that handler only in the pinned reference slave). Before CONFIG, an
 * attempt sends DISCONNECT. An idle peer acknowledges it with status 0 and
 * posts no event (measured on the installed C6, 2026-12-08), so the owner
 * tracks whether a CONNECT of its own may still be active: set before each
 * CONNECT is sent, cleared when a DOWN is observed, set while the peer state
 * is unknown. While it is set, the attempt waits until the DOWN of its leave
 * has been dispatched; every event of an earlier attempt precedes it. While
 * it is clear, every earlier CONNECT has had its DOWN observed and the peer
 * is idle. Only an UP observed after this attempt's CONNECT can then
 * complete the attempt. Every attempt is fenced, so no event of an earlier
 * attempt is still queued when a CONNECT is sent and a DOWN observed after
 * it belongs to that CONNECT.
 *
 * A DOWN of an earlier attempt can be taken for the leave's own DOWN. The
 * real one then arrives after CONNECT and fails the attempt: a wrong
 * attribution can only fail closed, never report a foreign success. */
static inline int p4_wifi_leave_observed(int required,
    const struct p4_hosted_link_observation *event, uint32_t generation,
    uint32_t disconnect_revision)
{
    if (!required)
        return 1;
    return event->generation == generation &&
           event->revision > disconnect_revision &&
           event->kind == P4_HOSTED_LINK_DOWN && event->status == 0;
}

#endif
