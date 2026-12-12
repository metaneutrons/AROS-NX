/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_DEVICE_BRIDGE_H
#define P4_WIFI_DEVICE_BRIDGE_H

#include <exec/types.h>
#include "hosted_scan.h"
#include "fullmac_policy.h"

#define P4_WIFI_DEVICE_BRIDGE_ABI 12u
/* ABI12 extends the owned association target with explicit FullMAC policy.
 * Exact-version clients and resource must rebuild together. */
#define P4_WIFI_DEVICE_BRIDGE_NAME "esphosted.resource"

struct P4WifiBase;
/* Correlated current-AP observations only. UID0 hints make this UNKNOWN,
 * never DOWN. DOWN requires the peer's exact NOT_CONNECT response. */
#define P4_WIFI_LINK_UNKNOWN 0u
#define P4_WIFI_LINK_UP 1u
#define P4_WIFI_LINK_DOWN 2u
/* The existing committed link can carry data during a periodic AP check. */
#define P4_WIFI_LINK_CHECKING 3u
/* ABI7 nonblocking maintenance handshake. All status is protected by the
 * resource client_lock; only the owner task touches SDIO. A lease request
 * fences client work, then the owner drains requests and confirms WiFiStop.
 * ACTIVE is a host/peer quiescence claim, not update permission or recovery.
 * This handshake itself exposes no OTA commands. Tokens never wrap or get reused.
 * Only the requesting task may poll/release its token. Lease expiry retires
 * the owner; it never silently restores traffic after an abandoned updater.
 * Release is asynchronous: owner confirms WiFiStart, publishes ready again,
 * but the device remains administratively offline/unassociated. */
#define P4_WIFI_MAINT_IDLE 0u
#define P4_WIFI_MAINT_REQUESTED 1u
#define P4_WIFI_MAINT_ACTIVE 2u
#define P4_WIFI_MAINT_RELEASING 3u
#define P4_WIFI_MAINT_FAILED 4u
#define P4_WIFI_MAINT_RELEASED 5u
#define P4_WIFI_MAINT_BUSY 6u /* transient lock contention, retry polling */
#define P4_WIFI_MAINT_LEASE_US 30000000u
/* ABI9 terminal handoff, NOT OTA admission. Queue only from ACTIVE, using the
 * original requester/token. TRUE queues; maintenance_poll must report FENCED
 * before handoff is confirmed. The owner validates its host epoch under a
 * bounded acquisition, then retains a silent fence even after lease expiry.
 * No radio start, protocol cleanup, CLOSE/reset or automatic recovery is
 * allowed after acceptance. A failed handoff remains failed and fenced.
 * mode is a conservative caller disposition, not proof of an OTA outcome.
 * OTA dispatch marks this obligation BEFORE attempting BEGIN.
 * ABI10 adds optional owned-job hooks; full transfer budget remains open. */
#define P4_WIFI_MAINT_FENCING 7u
#define P4_WIFI_MAINT_FENCED 8u
#define P4_WIFI_MAINT_FENCE_INCOMPLETE 1u
#define P4_WIFI_MAINT_FENCE_COMMIT_UNKNOWN 2u
#define P4_WIFI_MAINT_FENCE_WAIT_REBOOT 3u
/* ABI8 read-only discovery job, inside ACTIVE maintenance. Only the requesting
 * task/token can queue or copy a result. One queued job, monotonically increasing
 * nonzero nonce, no pointer retention. READY means completed RPC, not successful
 * inventory: remote_status must be zero and inventory_size nonzero. Inventory
 * is canonical negotiated version2 bytes, NOT the raw installed partition table.
 * Token/generation/UID/nonce identify this observation, not peer authentication
 * or reset freshness. Requery and independently revalidate before any write.
 * Release, expiry and session retirement discard the internal result. A copied
 * result may be displayed as historical data after release, but must not be
 * used as live session/write authority outside its lease. */
#define P4_WIFI_DISCOVERY_IDLE 0u
#define P4_WIFI_DISCOVERY_REQUESTED 1u
#define P4_WIFI_DISCOVERY_READY 2u
#define P4_WIFI_DISCOVERY_UNSUPPORTED 3u
#define P4_WIFI_DISCOVERY_FAILED 4u
#define P4_WIFI_DISCOVERY_BUSY 5u
#define P4_WIFI_DISCOVERY_MAX 1064u
struct p4_wifi_discovery_result {
    ULONG token, generation, uid, nonce;
    LONG remote_status;
    ULONG inventory_size;
    UBYTE inventory[P4_WIFI_DISCOVERY_MAX];
};
/* Credential-free confirmed AP snapshot. Only the serialized service caller
 * may copy it after associate returns TRUE; hints and requested targets are
 * not substitutes for the peer's correlated current-AP result. */
struct p4_wifi_link_info {
    UBYTE ssid[33];
    ULONG ssid_length;
    UBYTE bssid[6];
    ULONG channel;
    ULONG authmode;
};
static inline BOOL p4_wifi_link_info_equal(const struct p4_wifi_link_info *a,
                                         const struct p4_wifi_link_info *b)
{
    ULONG i;
    if (!a->ssid_length || a->ssid_length > 32 ||
        a->ssid_length != b->ssid_length || a->channel != b->channel ||
        a->authmode != b->authmode)
        return FALSE;
    for (i = 0; i < sizeof(a->bssid); ++i)
        if (a->bssid[i] != b->bssid[i]) return FALSE;
    for (i = 0; i < a->ssid_length; ++i)
        if (a->ssid[i] != b->ssid[i]) return FALSE;
    return TRUE;
}

/* Owned input; no caller tag/string pointers survive BeginIO.
 * Legacy profile0 is open/WPA2-PSK. Typed profiles mirror the separately
 * negotiated public FullMAC profile values, not its structs or pointers.
 * password is WPA2 printable8..63/exactly64 hexadecimal PSK bytes, or a
 * distinct SAE password1..63 non-NUL bytes. Never derive a PSK from SAE.
 * The caller must volatile-wipe its copy after the bounded operation. */
#define P4_WIFI_FULLMAC_OPEN 1u
#define P4_WIFI_FULLMAC_WPA2_CCMP 2u
#define P4_WIFI_FULLMAC_SAE_CCMP_PMF 4u
struct p4_wifi_association_target {
    UBYTE ssid[32];
    ULONG ssid_length;
    UBYTE password[64];
    ULONG password_length;
    UBYTE bssid[6];
    BOOL bssid_set;
    ULONG channel; /* zero permits automatic selection */
    ULONG authmode; /* zero=open, three=WPA2-PSK, six=pure WPA3-SAE */
    ULONG fullmac_profile; /* zero retains the legacy options contract */
    ULONG pmf_required;
    ULONG sae_pwe_h2e; /* IDF wire enum: 1=HNP, 2=H2E, 3=BOTH; not a bitmask */
    ULONG diagnostic_risk_accepted; /* explicit per-attempt policy, not proof */
};
/* Called outside controller ownership. It must be nonblocking, may take the
 * device unit lock, and must not re-enter transport or close/detach. */
struct p4_wifi_association_cancel {
    APTR context;
    BOOL (*cancelled)(APTR);
};
/* Owned default-config scan result. At most eight APs are retained locally;
 * total_count is the peer's earlier count, not an atomic snapshot guarantee.
 * Security fields are summaries, not captured Beacon/RSN/WPA IEs. */
struct p4_wifi_scan_result {
    struct p4_hosted_scan_records aps;
    ULONG total_count;
    BOOL truncated;
    BOOL empty_records_workaround;
};
/* Private port contract, not a public SANA-II ABI. The client and callback
 * table remain live until detach returns. service/frame/stopped run in owner task context,
 * outside the SDMMC semaphore, serialized by the client's registration lock.
 * Never attach/detach from a callback. Device close must not hold its own
 * semaphore while calling detach. No callback may retain frame pointers.
 * service may call send_frame, scan, associate or disconnect; frame/ready/stopped may not
 * access transport. scan/associate suppress transport re-entry throughout.
 * No callback may wait for another client callback or invoke user code which
 * closes the device. Permanent noexpunge modules protect callback code. The
 * device registers its permanent unit once and keeps it across last Close;
 * detach is not a CloseDevice hook and may wait outside Forbid. ready can also
 * run synchronously in attach's caller: metadata only, nonblocking. */
/* Optional Bluetooth HCI client of the same radio process, independent of
 * the Wi-Fi client and of association. Same rules as the Wi-Fi callbacks:
 * owner task context, serialized by client_lock, never attach/detach from a
 * callback, no retained pointers. service may call hci_send. packet receives
 * one complete H4 packet, type byte first, and has no return value: a client
 * without room drops and counts. ready means the C6 transport is up; the
 * controller state is unknown and the client starts with HCI_Reset. stopped
 * means the transport went away (radio ended or C6 maintenance); a later
 * ready is a fresh controller. */
struct p4_hci_callbacks {
    void (*service)(APTR client, struct P4WifiBase *radio);
    void (*packet)(APTR client, const UBYTE *packet, ULONG length);
    void (*ready)(APTR client);
    void (*stopped)(APTR client);
};

struct p4_wifi_device_callbacks {
    void (*service)(APTR client, struct P4WifiBase *radio);
    /* TRUE means consumed or deliberately dropped (no reader/filter/full).
     * FALSE is a fatal client invariant failure and retires the session;
     * normal packet loss must update device statistics and return TRUE. */
    BOOL (*frame)(APTR client, const UBYTE *frame, ULONG length);
    void (*ready)(APTR client, const UBYTE *mac);
    void (*stopped)(APTR client);
};

/* Credential enablement requires separate, default-off C6 and host privacy/
 * recovery release assertions. A source build proves neither hardware gate.
 * Attachment does not start/reset a radio or establish association. While
 * the radio process is still bringing the owner up, attach registers the
 * client without calling ready; ready follows when the owner publishes its
 * MAC, or stopped when the process ends without one. Attach is refused once
 * no owner can become ready any more.
 * send_frame is owner-task-only and returns after bounded transmission, not
 * after IP delivery. Request ownership and cancellation stay in the device.
 * scan is also owner-service-only, bounded by one aggregate eight-second
 * deadline. It runs without a client unit lock, returns owned results only on
 * success, and leaves output unchanged on failure. The output must not alias
 * resource/transport state. No scan filters or credentials are supplied.
 * associate is owner-service-only and uses one aggregate eight-second budget.
 * It disconnects/verifies absence before configuration, then confirms the
 * current AP against the target and revalidates the live host epoch. TRUE is a
 * current-target snapshot, not causal attribution of UID0 events or IP proof.
 * associate never opens the traffic gate. ABI5 publishes confirmed_ap on TRUE
 * under client_lock; failure after entry and link hints clear that snapshot.
 * On TRUE, its service caller must
 * revalidate its owned attempt/opener/online token under the device unit lock
 * before setting associated and publishing CONNECT together. The caller owns
 * client_lock throughout that serialized service callback. Events can dispatch
 * recursively inside association RPCs, but no transport call may occur between
 * the returned snapshot's lifecycle fence and publication. Owner event dispatch
 * then cannot interleave that commit. Device RX/TX must also check its committed
 * link/token under unit lock so concurrent Close/Offline/supersession can
 * invalidate traffic immediately, without taking client_lock in reverse order.
 * After an entered operation, failed/cancelled results leave associated false;
 * invalid calls refused before entry do not mutate an existing link. A native
 * new selection must invalidate its own committed link before starting work.
 * A rejected queue completion must not set associated. ABI4 changed this success
 * semantic: an older client expecting associate to open traffic must be refused.
 * association_enabled requires the host privacy/recovery release assertion
 * plus either the C6 assertion or the declared C6 firmware trust boundary,
 * or an explicit owner-required diagnostic test-risk exception.
 * The exception verifies neither hardware gate and never grants OTA permission.
 * An open target does not itself grant association. Failure/cancellation
 * never permits traffic. Neither ready nor S2_ONLINE establishes link-up. */

/* ABI6 disconnect is owner-service-only, under client_lock and without a
 * device unit lock. It uses one aggregate eight-second deadline, verifies
 * NOT_CONNECT under a stable event revision and live host epoch, and leaves
 * traffic closed. Failure is not proof of radio absence. UNKNOWN/UP/DOWN and
 * observed_ap are owner-published under client_lock; the native device must
 * compare UP against its still-current accepted identity before reopening
 * traffic. Observations never create an unsolicited new association. */

#endif
