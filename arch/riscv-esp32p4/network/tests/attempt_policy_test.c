/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
/* Model check of typed-attempt attribution (attempt_policy.h).
 *
 * The model follows wifi_device_associate: DISCONNECT, wait for absence and
 * (fence) the leave's DOWN, CONFIG, CONNECT, then poll until a fresh UP after
 * CONNECT matches the target and the current AP query. Every schedule of
 * event delivery between the queries is explored. Old and new attempts use
 * the same SSID, BSSID and authmode, so only ordering can tell them apart.
 *
 * Positive: with a peer that connects only on CONNECT, no schedule completes
 * the attempt from an earlier attempt's events, and a successful new attempt
 * completes when its UP is delivered.
 * The fence is required while a CONNECT may be active, derived from what was
 * observed: set at CONNECT, cleared by a delivered DOWN. An idle peer
 * acknowledges DISCONNECT with 0 and posts no event.
 * Counter-probes: requiring the DOWN whenever DISCONNECT returned 0 never
 * completes an attempt from an idle peer. Without the fence, an earlier
 * attempt's UP can complete a
 * new attempt that did connect, so its reported negotiated security may be
 * the old one (a WPA2 profile on a transition BSS negotiates SAE or WPA2).
 * With a peer that reconnects on its own, a failed new attempt can report
 * the old connection as its success. */
#include <stdio.h>
#include <string.h>
#include "attempt_policy.h"

enum tag { OLD, LEAVE, NEW };
enum peer_state { IDLE, CONNECTED_OLD, CONNECTING_OLD, CONNECTING_NEW,
                  CONNECTED_NEW };
enum { MAXQ = 8, STEPS = 5, GEN = 7 };

struct ev { int kind; int tag; };
struct sim {
    struct ev q[MAXQ]; int qn;            /* posted, not yet dispatched */
    struct p4_hosted_link_observation obs;
    int obs_tag;
    int peer;
    int rogue_pending;                    /* peer may reconnect old on its own */
    int outstanding;                      /* host: CONNECT whose DOWN is unseen */
};

struct config { int fence, rogue, new_ok, status_rule; };
static unsigned long schedules, false_success, true_success;
static unsigned long prior_success[3];
static int current_prior;

static void post(struct sim *s, int kind, int tag)
{
    if (s->qn < MAXQ) { s->q[s->qn].kind = kind; s->q[s->qn].tag = tag; ++s->qn; }
}

static void deliver(struct sim *s, int n)
{
    int i;
    for (i = 0; i < n; ++i) {
        s->obs.generation = GEN;
        s->obs.revision++;
        s->obs.kind = (uint32_t)s->q[i].kind;
        s->obs.status = 0;
        s->obs_tag = s->q[i].tag;
        if (s->q[i].kind == P4_HOSTED_LINK_DOWN) s->outstanding = 0;
    }
    memmove(s->q, s->q + n, (size_t)(s->qn - n) * sizeof(s->q[0]));
    s->qn -= n;
}

static int connected(const struct sim *s)
{
    return s->peer == CONNECTED_OLD || s->peer == CONNECTED_NEW;
}

/* Peer progress that may happen between any two host steps. */
static void peer_rogue(struct sim *s)
{
    if (s->rogue_pending && s->peer == IDLE) {
        s->rogue_pending = 0;
        s->peer = CONNECTED_OLD;
        post(s, P4_HOSTED_LINK_UP_HINT, OLD);
    }
}

static void connect_phase(struct sim s, const struct config *c,
                          uint32_t connect_rev, int step);

static void leave_phase(struct sim s, const struct config *c, int required,
                        uint32_t disconnect_rev, int step)
{
    int n, rogue;
    if (step == STEPS) { ++schedules; return; }      /* deadline: fails */
    for (rogue = 0; rogue <= (s.rogue_pending ? 1 : 0); ++rogue)
        for (n = 0; n <= s.qn; ++n) {
            struct sim t = s;
            if (rogue) peer_rogue(&t);
            deliver(&t, n);
            if (connected(&t)) {              /* query: still connected */
                leave_phase(t, c, required, disconnect_rev, step + 1);
                continue;
            }
            if (c->fence && !p4_wifi_leave_observed(required, &t.obs, GEN,
                                                    disconnect_rev)) {
                leave_phase(t, c, required, disconnect_rev, step + 1);
                continue;
            }
            /* CONFIG, then CONNECT. */
            {
                uint32_t connect_rev = t.obs.revision;
                t.outstanding = 1;
                if (t.peer == IDLE) t.peer = CONNECTING_NEW;
                connect_phase(t, c, connect_rev, 0);
            }
        }
}

static void connect_phase(struct sim s, const struct config *c,
                          uint32_t connect_rev, int step)
{
    int n, rogue;
    if (step == STEPS) { ++schedules; return; }
    if (s.peer == CONNECTING_NEW) {           /* outcome may be posted now */
        struct sim t = s;
        if (c->new_ok) { t.peer = CONNECTED_NEW; post(&t, P4_HOSTED_LINK_UP_HINT, NEW); }
        else { t.peer = IDLE; post(&t, P4_HOSTED_LINK_DOWN, NEW); }
        connect_phase(t, c, connect_rev, step);
    }
    for (rogue = 0; rogue <= (s.rogue_pending ? 1 : 0); ++rogue)
        for (n = 0; n <= s.qn; ++n) {
            struct sim t = s;
            if (rogue) peer_rogue(&t);
            deliver(&t, n);
            /* Fresh correlated AP query: connected means status 0 with the
             * same identity for either attempt. Success needs an UP after
             * CONNECT as the latest observation. */
            if (connected(&t) && t.obs.generation == GEN &&
                t.obs.revision > connect_rev &&
                t.obs.kind == P4_HOSTED_LINK_UP_HINT) {
                ++schedules;
                if (t.obs_tag == NEW && t.peer == CONNECTED_NEW) {
                    ++true_success; ++prior_success[current_prior];
                } else ++false_success;
                continue;
            }
            if (!connected(&t) && t.obs.revision > connect_rev &&
                t.obs.kind == P4_HOSTED_LINK_DOWN) { ++schedules; continue; }
            connect_phase(t, c, connect_rev, step + 1);
        }
}

/* prior: 0 idle, 1 connected old (UP still queued or delivered),
 * 2 connecting old with its UP or DOWN outcome queued. */
static void run_prior(const struct config *c, int prior, int variant)
{
    struct sim s;
    int required;
    uint32_t disconnect_rev;
    memset(&s, 0, sizeof(s));
    s.obs.generation = GEN;
    s.obs.revision = 1;
    s.obs.kind = P4_HOSTED_LINK_STATION_START;
    s.obs_tag = OLD;
    s.rogue_pending = c->rogue;
    s.outstanding = prior != 0;               /* an earlier CONNECT was sent */
    if (prior == 1) {
        s.peer = CONNECTED_OLD;
        if (variant) post(&s, P4_HOSTED_LINK_UP_HINT, OLD);
        else { s.obs.revision++; s.obs.kind = P4_HOSTED_LINK_UP_HINT; }
    } else if (prior == 2) {
        s.peer = CONNECTING_OLD;
        post(&s, variant ? P4_HOSTED_LINK_DOWN : P4_HOSTED_LINK_UP_HINT, OLD);
        if (!variant) s.peer = CONNECTED_OLD;
        else s.peer = IDLE;
    }
    disconnect_rev = s.obs.revision;
    /* DISCONNECT is acknowledged with 0 either way; only an active or
     * connecting peer posts the leave's DOWN. */
    required = c->status_rule ? 1 : s.outstanding;
    if (s.peer != IDLE) { s.peer = IDLE; post(&s, P4_HOSTED_LINK_DOWN, LEAVE); }
    current_prior = prior;
    leave_phase(s, c, required, disconnect_rev, 0);
}

static void run(const struct config *c)
{
    int prior, variant;
    schedules = false_success = true_success = 0;
    prior_success[0] = prior_success[1] = prior_success[2] = 0;
    for (prior = 0; prior <= 2; ++prior)
        for (variant = 0; variant <= 1; ++variant)
            run_prior(c, prior, variant);
}

int main(void)
{
    struct config honest_ok = {1, 0, 1, 0}, honest_fail = {1, 0, 0, 0};
    struct config no_fence = {0, 0, 1, 0}, rogue = {1, 1, 0, 0};
    struct config status_rule = {1, 0, 1, 1};
    int failures = 0;

    run(&honest_ok);
    printf("fenced, honest peer, new attempt succeeds: %lu schedules, "
           "%lu true, %lu false\n", schedules, true_success, false_success);
    if (false_success || !prior_success[0] || !prior_success[1] ||
        !prior_success[2]) ++failures;

    run(&honest_fail);
    printf("fenced, honest peer, new attempt fails: %lu schedules, "
           "%lu true, %lu false\n", schedules, true_success, false_success);
    if (false_success || true_success) ++failures;

    run(&status_rule);
    printf("counter-probe, DOWN required on every 0 ACK: idle peer "
           "completes %lu attempts\n", prior_success[0]);
    if (prior_success[0] || false_success) ++failures;

    run(&no_fence);
    printf("counter-probe, no fence: %lu schedules, %lu false\n",
           schedules, false_success);
    if (!false_success) ++failures;

    run(&rogue);
    printf("counter-probe, peer reconnects on its own: %lu schedules, "
           "%lu false\n", schedules, false_success);
    if (!false_success) ++failures;

    if (failures) { printf("FAIL (%d)\n", failures); return 1; }
    printf("PASS\n");
    return 0;
}
