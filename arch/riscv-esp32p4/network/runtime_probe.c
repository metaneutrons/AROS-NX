/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
/* Native opt-in SDIO reset/bootstrap and setup/restoration. An additional
 * explicit diagnostic enables bounded OPEN/INIT with Fn0/CLOSE cleanup.
 * Optional one-shot Init/STA/Start/GetMAC follows the startup reply. This is not a WLAN
 * data-plane client. Separate CCCR reset/query diagnostic. ABI10 exposes
 * optional owned OTA-job hooks; C6 writes remain release-gated and the
 * frontend update action is unavailable. */
#include <aros/asmcall.h>
#include <aros/debug.h>
#include <aros/symbolsets.h>
#include <exec/resident.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dosextens.h>
#include <utility/tagitem.h>
#include "../board/board.h"
#include "../sdmmc/command.h"
#include "../sdmmc/registers.h"
#include "../sdmmc/memory.h"
#include "runtime_probe.h"
#include "radio_reset.h"
#ifndef P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED
#define P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED 0
#endif
#ifndef P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED
#define P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED 0
#endif
#ifndef P4_WIFI_C6_UPDATE_RECOVERY_VERIFIED
#define P4_WIFI_C6_UPDATE_RECOVERY_VERIFIED 0
#endif
#ifndef P4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED
#define P4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED 0
#endif
#if defined(P4_JC1060_PANEL_V2) && P4_JC1060_PANEL_V2 && \
    P4_WIFI_HOSTED_OWNER && P4_WIFI_SDIO_SETUP && P4_WIFI_HOSTED_INIT
/* Tested on the Guition new-panel V2; keep identification/setup conservative. */
#if defined(P4_WIFI_SDIO_HIGH_SPEED_TEST) && P4_WIFI_SDIO_HIGH_SPEED_TEST
#define P4_WIFI_SDIO_DATA_CLOCK_HZ 40000000UL
#else
#define P4_WIFI_SDIO_DATA_CLOCK_HZ 4000000UL
#endif
#else
#define P4_WIFI_SDIO_DATA_CLOCK_HZ 0UL
#endif
#ifndef P4_WIFI_SDIO_HIGH_SPEED_TEST
#define P4_WIFI_SDIO_HIGH_SPEED_TEST 0
#endif
#if P4_WIFI_SDIO_HIGH_SPEED_TEST && !P4_WIFI_SDIO_DATA_CLOCK_HZ
#error "The high-speed SDIO trial requires the Guition V2 hosted owner"
#endif
#ifndef P4_WIFI_SDIO_4BIT_TEST
#define P4_WIFI_SDIO_4BIT_TEST 0
#endif
#if P4_WIFI_SDIO_4BIT_TEST && !P4_WIFI_SDIO_DATA_CLOCK_HZ
#error "The four-bit SDIO trial requires the Guition V2 hosted owner"
#endif
#define WIFI_CTYPE_4BIT_SLOT1 (1UL << 1)
#define WIFI_CTYPE_8BIT_SLOT1 (1UL << 17)
#ifndef P4_WIFI_GUITION_BGN_PROFILE
#if defined(P4_JC1060_PANEL_V2) && P4_JC1060_PANEL_V2 && P4_WIFI_HOSTED_OWNER
#define P4_WIFI_GUITION_BGN_PROFILE 1
#else
#define P4_WIFI_GUITION_BGN_PROFILE 0
#endif
#endif
#if P4_WIFI_GUITION_BGN_PROFILE != 0 && P4_WIFI_GUITION_BGN_PROFILE != 1
#error "P4_WIFI_GUITION_BGN_PROFILE must be exactly 0 or 1"
#endif
#if P4_WIFI_GUITION_BGN_PROFILE && !P4_WIFI_HOSTED_OWNER
#error "The Guition B/G/N profile requires the hosted owner"
#endif
#if P4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED && !P4_WIFI_HOSTED_OWNER
#error "Diagnostic association requires the persistent owner"
#endif
#if P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED && !P4_WIFI_HOSTED_OWNER
#error "C6 verified association requires the persistent owner"
#endif
#if P4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY && !P4_WIFI_HOSTED_OWNER
#error "the C6 trust-boundary release requires the persistent owner"
#endif
#if P4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY && P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED
#error "C6 privacy/recovery is either verified or a declared trust boundary, not both"
#endif
#if P4_WIFI_C6_UPDATE_RECOVERY_VERIFIED && !P4_WIFI_HOSTED_OWNER
#error "C6 verified update requires the persistent owner"
#endif
/* Independent bootstrap-update release assertion, never credential
 * permission. Static/resource-private; callers cannot set it via ABI10.
 * Installing the C6 privacy fix must not require that fix already installed.
 * Still requires verified host staging/recovery and independent C6 restore,
 * full-transfer qualification, plus each job's source/layout/target proofs. */
static BOOL wifi_ota_update_enabled = FALSE;
#include "sdio_probe.h"
#include "sdio_commands.h"
#if P4_WIFI_HOSTED_INIT
#if !P4_WIFI_SDIO_SETUP || P4_WIFI_SDIO_RESET_QUERY
#error "Hosted INIT requires setup and must not use reset-query"
#endif
#include "hosted_open.h"
#endif
#if P4_WIFI_HOSTED_REPLY
#if !P4_WIFI_HOSTED_INIT
#error "Hosted reply requires the explicit INIT gate"
#endif
#include "hosted_config.h"
#include "hosted_tx.h"
#endif
#if P4_WIFI_HOSTED_OWNER
#if !P4_WIFI_HOSTED_REPLY || P4_WIFI_HOSTED_SCAN || P4_WIFI_HOSTED_MAC
#error "Hosted owner requires reply and excludes one-shot MAC/scan diagnostics"
#endif
#include "hosted_owner.h"
#include "wifi_owner_wait.h"
#include "auth_policy.h"
#include "attempt_policy.h"
#include "wifi_dat1.h"
#include "hosted_wifi.h"
#include "hosted_mac.h"
#include "hosted_link.h"
#include "hosted_events.h"
#include "hosted_discovery.h"
#include "hosted_ota.h"
#include "owner_ota.h"
#include "owner_ota_queue.h"
#include <proto/kernel.h>
#include <proto/task.h>
#ifndef P4_WIFI_OWNER_CPU
#define P4_WIFI_OWNER_CPU 1
#endif
#if P4_WIFI_OWNER_CPU < 0 || P4_WIFI_OWNER_CPU > 1
#error "P4 owner CPU must be 0 or 1"
#endif
#endif
#if P4_WIFI_HOSTED_MAC
#if !P4_WIFI_HOSTED_REPLY
#error "Hosted MAC requires the explicit startup reply gate"
#endif
#include "hosted_startup.h"
/* Exact successful reference-app IDF6 profile, preprocessed from its actual
 * build. NVS is explicitly disabled by reference.c. This is source-derived
 * compatibility, not installed C6 binary lineage or a generic IDF default. */
#endif
#if P4_WIFI_HOSTED_MAC || P4_WIFI_HOSTED_OWNER
static const struct p4_hosted_wifi_config wifi_reference_profile = {
    10, 32, 0, 16, 0, 0, 0, 1, 1, 0, 0, 0, 6, 0, 752, 32,
    UINT64_C(129), 1, 7, INT32_C(0x1f2f3f4f)
};
#endif
#if P4_WIFI_HOSTED_SCAN
#if !P4_WIFI_HOSTED_MAC
#error "Hosted scan requires successful typed WiFi initialization and MAC"
#endif
#include "hosted_scan_sequence.h"
#endif
#if P4_WIFI_SDIO_RESET_QUERY
#include "sdio_reset_query.h"
#if P4_WIFI_SDIO_SETUP
#error "Reset-query diagnostic must not enable function setup"
#endif
#endif
#if P4_WIFI_SDIO_SETUP
#include "sdio_setup.h"
#include "sdio_restore.h"
#endif
#include LC_LIBDEFS_FILE

struct ExecBase *SysBase;
struct DosLibrary *DOSBase;
static struct P4WifiBase *wifi_resource_base;

/* The noexpunge device registers its permanent unit, not an opener. Closing
 * an opener therefore never waits for registration or transport ownership. */
static BOOL wifi_device_attach(struct P4WifiBase *base, APTR client,
    const struct p4_wifi_device_callbacks *callbacks)
{
    BOOL accepted = FALSE;
    if (!base || !client || !callbacks || !callbacks->service ||
        !callbacks->frame || !callbacks->ready || !callbacks->stopped)
        return FALSE;
    if (!AttemptSemaphore(&base->client_lock)) {
        bug("[WiFi] attach refused: owner holds the client lock\n");
        return FALSE;
    }
    if (!base->client &&
        (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
         base->maintenance_state == P4_WIFI_MAINT_RELEASED)) {
        if (base->ready && base->runtime && base->owner_task) {
            base->client = client;
            base->callbacks = callbacks;
            callbacks->ready(client, base->mac);
            accepted = TRUE;
        } else if (!base->ready && !base->owner_finished) {
            /* The owner is still starting: it calls ready under this lock
             * when it publishes the MAC, and the runner calls stopped when
             * it ends without one. */
            base->client = client;
            base->callbacks = callbacks;
            accepted = TRUE;
        }
    }
    if (!accepted)
        bug("[WiFi] attach refused: ready=%u finished=%u maint=%lu client=%u\n",
            (unsigned)!!base->ready, (unsigned)!!base->owner_finished,
            (unsigned long)base->maintenance_state, (unsigned)!!base->client);
    ReleaseSemaphore(&base->client_lock);
    return accepted;
}

/* Not a CloseDevice hook. Reserved for teardown outside Forbid, after client
 * queues have retired; permanent device registration normally never detaches. */
static void wifi_device_detach(struct P4WifiBase *base, APTR client)
{
    if (!base || !client) return;
    ObtainSemaphore(&base->client_lock);
    if (base->client == client) {
        base->client = NULL;
        base->callbacks = NULL;
    }
    ReleaseSemaphore(&base->client_lock);
}

static BOOL wifi_hci_firmware_has_bt(const struct P4WifiBase *base);

/* The Wi-Fi session is up and its firmware carries HCI over SDIO. */
static BOOL wifi_hci_link_up(const struct P4WifiBase *base)
{
    return base->ready && base->runtime && base->owner_task &&
           (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
            base->maintenance_state == P4_WIFI_MAINT_RELEASED) &&
           wifi_hci_firmware_has_bt(base);
}

static BOOL wifi_hci_transport_up(const struct P4WifiBase *base)
{
    return wifi_hci_link_up(base) && base->hci_bt_state == P4_WIFI_BT_ON;
}

/* Caller holds client_lock. A C6 image without HCI over SDIO never answers
 * HCI, so the client is stopped instead of left waiting. While the
 * controller is still off, the owner publishes ready once it has enabled it
 * (wifi_owner_bt_service). */
static void wifi_hci_ready(struct P4WifiBase *base)
{
    if (!base->hci_client || !base->hci_callbacks)
        return;
    if (!wifi_hci_firmware_has_bt(base)) {
        bug("[BT] C6 firmware has no HCI over SDIO\n");
        base->hci_callbacks->stopped(base->hci_client);
    } else if (base->hci_bt_state == P4_WIFI_BT_ON) {
        base->hci_callbacks->ready(base->hci_client);
    }
}

/* Caller holds client_lock. */
static void wifi_hci_stopped(struct P4WifiBase *base)
{
    if (base->hci_client && base->hci_callbacks)
        base->hci_callbacks->stopped(base->hci_client);
}

static BOOL wifi_device_hci_attach(struct P4WifiBase *base, APTR client,
                                   const struct p4_hci_callbacks *callbacks)
{
    BOOL accepted = FALSE;
    if (!base || !client || !callbacks || !callbacks->service ||
        !callbacks->packet || !callbacks->ready || !callbacks->stopped)
        return FALSE;
    /* Waits for an owner callback to finish; callbacks never attach, so
     * this cannot be re-entered from the owner. */
    ObtainSemaphore(&base->client_lock);
    if (!base->hci_client) {
        if (base->ready && base->runtime && !wifi_hci_firmware_has_bt(base)) {
            /* The firmware is known and has no Bluetooth: refuse now rather
             * than register a client that would never become ready. */
            bug("[BT] C6 firmware has no HCI over SDIO\n");
        } else if (wifi_hci_transport_up(base)) {
            base->hci_client = client;
            base->hci_callbacks = callbacks;
            callbacks->ready(client);
            accepted = TRUE;
        } else if (!base->owner_finished) {
            /* Registered now; ready or stopped follows from the owner. */
            base->hci_client = client;
            base->hci_callbacks = callbacks;
            accepted = TRUE;
        }
    }
    ReleaseSemaphore(&base->client_lock);
    return accepted;
}

static void wifi_device_hci_detach(struct P4WifiBase *base, APTR client)
{
    if (!base || !client) return;
    ObtainSemaphore(&base->client_lock);
    if (base->hci_client == client) {
        base->hci_client = NULL;
        base->hci_callbacks = NULL;
        /* A failed enable is retried for the next client; the owner turns
         * an enabled controller off on its next pass. */
        if (base->hci_bt_state == P4_WIFI_BT_FAILED)
            base->hci_bt_state = P4_WIFI_BT_OFF;
    }
    ReleaseSemaphore(&base->client_lock);
}

static BOOL wifi_device_send(struct P4WifiBase *, const UBYTE *, ULONG);
static BOOL wifi_device_hci_send(struct P4WifiBase *, UBYTE, const UBYTE *,
                                 ULONG);
static BOOL wifi_device_associate(struct P4WifiBase *,
    const struct p4_wifi_association_target *,
    const struct p4_wifi_association_cancel *);

#if P4_WIFI_HOSTED_OWNER
APTR KernelBase;
APTR TaskResBase;

/* SetTaskAffinity copies the mask; unlike a transferred NP_Affinity mask,
 * the caller can free it on either success or failure. Pin only this radio
 * process, before any controller access; leave legacy DOS/GUI placement alone. */
static int wifi_owner_pin(void)
{
#if defined(__AROSEXEC_SMP__)
    APTR mask;
    BOOL changed;
    KernelBase = OpenResource("kernel.resource");
    TaskResBase = OpenResource("task.resource");
    if (!KernelBase || !TaskResBase || KrnGetCPUCount() <= P4_WIFI_OWNER_CPU)
        return 0;
    mask = KrnAllocCPUMask();
    if (!mask)
        return 0;
    KrnClearCPUMask(mask);
    KrnGetCPUMask(P4_WIFI_OWNER_CPU, mask);
    changed = SetTaskAffinity(NULL, mask);
    KrnFreeCPUMask(mask);
    if (!changed)
        return 0;
    Delay(1); /* Scheduling point before verifying the actual running hart. */
    return KrnGetCPUNumber() == P4_WIFI_OWNER_CPU;
#else
    return P4_WIFI_OWNER_CPU == 0;
#endif
}
#endif

#if P4_BOARD_WIFI_SDIO
#define WIFI_GPIO_BASE  (P4_HPPERIPH1_BASE + 0x20000)
#define WIFI_IOMUX_BASE (P4_HPPERIPH1_BASE + 0x21000)

struct wifi_refresh_frames;

#if P4_WIFI_HOSTED_OWNER && P4_WIFI_ASSOC_DIAGNOSTICS
/* Interarrival bins for large STA writes: <20, <90, 90..125, >125 ms.
 * Ignore inter-test idle periods longer than a second. */
struct wifi_tx_intervals {
    ULONG last, bins[4];
};

static void wifi_tx_interval(struct wifi_tx_intervals *samples, ULONG now)
{
    ULONG elapsed = now - samples->last;
    if (samples->last && elapsed < 1000000UL) {
        unsigned bin = elapsed < 20000 ? 0 : elapsed < 90000 ? 1 :
                       elapsed <= 125000 ? 2 : 3;
        ++samples->bins[bin];
    }
    samples->last = now;
}
#endif

struct wifi_probe_context
{
    struct P4SDMMCHost *host;
    ULONG generation;
    ULONG peer_clock;
#if P4_WIFI_SDIO_HIGH_SPEED_TEST
    UBYTE saved_speed;
    BOOL speed_written;
#endif
    struct P4HostCommandResult last;
#if P4_WIFI_SDIO_4BIT_TEST
    UBYTE bus_if_original;
    BOOL bus_if_written;
    BOOL wide_pins_configured;
    ULONG wide_input_select[3];
#endif
#if P4_WIFI_HOSTED_OWNER
#if P4_WIFI_ASSOC_DIAGNOSTICS
    struct wifi_tx_intervals queue_intervals, fifo_intervals;
#endif
    struct wifi_owner_waiter waiter;
    struct P4WifiDat1Wake dat1;
    ULONG dat1_mask;
    LONG dat1_bit;
    unsigned immediate_wakes;
    ULONG fifo_reads, fifo_writes, fifo_us, fifo_max_us;
    ULONG reg_ops, reg_us, tokens;
    BOOL dat1_observed;
    ULONG dat1_observed_us, dat1_to_fifo_us, dat1_samples;
    ULONG timed_wakes, work_wakes, dat1_wakes, report_started;
    ULONG owner_events;
    ULONG owner_last_event;
    BOOL owner_started;
    BOOL owner_init_seen;
    /* Owner-local one-shot history, never peer/UID-zero authentication.
     * Only the initial successful GPIO reset + startup may arm this path. */
    BOOL reset_fresh;
    BOOL first_join_pending;
    ULONG first_join_revision;
    /* TRUE from a CONNECT the peer may have accepted until a DOWN is
     * observed (attempt_policy.h). Unknown peer state counts as TRUE. */
    BOOL peer_connect_outstanding;
    struct p4_hosted_link_observation link_observation;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    BOOL link_diagnostic_valid;
    ULONG link_diagnostic_generation;
    LONG link_diagnostic_status;
    ULONG link_diagnostic_revision_before;
    ULONG link_diagnostic_revision_after;
    ULONG link_diagnostic_events;
    ULONG link_diagnostic_last_event;
    ULONG link_diagnostic_kind;
    ULONG link_diagnostic_reason;
#endif
    /* A current-AP snapshot is not authorization. Only the active association
     * workflow may combine it with policy/event/lifecycle acceptance. */
    struct p4_hosted_sta_ap_info link_snapshot;
    ULONG link_query_revision;
    ULONG link_query_started;
    struct wifi_refresh_frames *refresh_frames;
    BOOL link_snapshot_matches_hint;
    /* Credential-free acceptance retained only by a successful typed attempt.
     * The exact event revision prevents a later same-AP reconnect from
     * inheriting this acceptance. This is not peer-side attempt correlation. */
    ULONG accepted_profile;
    ULONG accepted_generation;
    ULONG accepted_revision;
    struct p4_wifi_link_info accepted_ap;
    BOOL association_active;
    BOOL association_ap_query_stale;
    BOOL association_exchanging;
    ULONG association_started;
    const struct p4_wifi_association_cancel *association_cancel;
    ULONG owner_boot_start;
    ULONG owner_open_start;
    BOOL owner_cleanup;
    ULONG scan_started;
    BOOL scan_active;
#endif
#if P4_WIFI_SDIO_RESET_QUERY
    ULONG rejected_r5;
    BOOL rejected_r5_valid;
#endif
};

static ULONG wifi_read(IPTR address)
{
    return *(volatile ULONG *)address;
}

static void wifi_write(IPTR address, ULONG value)
{
    *(volatile ULONG *)address = value;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

#if P4_BOARD_WIFI_RESET_GPIO >= 0
static uint32_t wifi_radio_read(void *context, uint32_t offset)
{
    (void)context;
    return wifi_read(WIFI_GPIO_BASE + offset);
}

static void wifi_radio_write(void *context, uint32_t offset, uint32_t value)
{
    (void)context;
    wifi_write(WIFI_GPIO_BASE + offset, value);
}

static void wifi_radio_wait(void *context, uint32_t microseconds)
{
    (void)context;
    Delay((microseconds + 19999u) / 20000u);
}
#endif

/* ESP-IDF f80e6467, esp32p4 register/hw_ver1 GPIO/IO_MUX contracts.
 * Only the profile's radio pins are touched; storage pins remain untouched.
 * Clock output0, CMD input/output1, D0 input/output2. Matrix peripheral OEN.
 * Internal pulls are not proof of sufficient external electrical pull-ups. */
static void wifi_pin(unsigned pin, BOOL output, unsigned signal)
{
    IPTR mux = WIFI_IOMUX_BASE + 4 + pin * 4;
    ULONG value = wifi_read(mux);
    value &= ~((1UL << 7) | (3UL << 10) | (7UL << 12));
    value |= (1UL << 8) | (1UL << 9) | (2UL << 10) | (1UL << 12);
    wifi_write(mux, value);
    /* GPIO_ENABLE W1TC/W1TS touches this pin only. */
    wifi_write(WIFI_GPIO_BASE + 0x28, 1UL << pin);
    wifi_write(WIFI_GPIO_BASE + 0x74 + pin * 4,
               wifi_read(WIFI_GPIO_BASE + 0x74 + pin * 4) & ~(1UL << 2));
    if (output)
    {
        wifi_write(WIFI_GPIO_BASE + 0x558 + pin * 4, signal);
        wifi_write(WIFI_GPIO_BASE + 0x24, 1UL << pin);
    }
}

static void wifi_configure_pins(void)
{
    wifi_pin(P4_BOARD_WIFI_CLK_GPIO, TRUE, 0);
    wifi_pin(P4_BOARD_WIFI_CMD_GPIO, TRUE, 1);
    wifi_pin(P4_BOARD_WIFI_D0_GPIO, TRUE, 2);
    wifi_pin(P4_BOARD_WIFI_D1_GPIO, FALSE, 0);
    wifi_pin(P4_BOARD_WIFI_D2_GPIO, FALSE, 0);
    wifi_pin(P4_BOARD_WIFI_D3_GPIO, FALSE, 0);
    wifi_write(WIFI_GPIO_BASE + 0x15c, P4_BOARD_WIFI_CMD_GPIO | (1UL << 7));
    wifi_write(WIFI_GPIO_BASE + 0x160, P4_BOARD_WIFI_D0_GPIO | (1UL << 7));
    /* IDF no-CD-pin contract: slot1 is permanently present. Endpoint127,
     * constant zero0x3e, matrix enabled. This is not the slave reset pin.
     * Leave card interrupt routing unchanged in this single-variable test. */
    wifi_write(WIFI_GPIO_BASE + 0x354, 0x3e | (1UL << 7));
    /* Only slot1 width and DDR bits; no PWREN/UHS voltage field on P4 v1.3. */
    wifi_write(P4_SDMMC_BASE + P4SD_CTYPE,
               wifi_read(P4_SDMMC_BASE + P4SD_CTYPE) &
                   ~(WIFI_CTYPE_4BIT_SLOT1 | WIFI_CTYPE_8BIT_SLOT1));
    wifi_write(P4_SDMMC_BASE + 0x74,
               wifi_read(P4_SDMMC_BASE + 0x74) & ~(1UL << 17));
    wifi_write(P4_SDMMC_BASE + P4SD_RST_N,
               wifi_read(P4_SDMMC_BASE + P4SD_RST_N) | (1UL << 1));
}

/* Read-only snapshots taken while owned, then reported after release.
 * Index order: CLKDIV, CLKSRC, CLKENA, CTYPE, RST_N, UHS, STATUS, CMD,
 * CMDARG, RINTSTS, GPIO_ENABLE, GPIO_IN, CMD_IN, D0_IN, CLK_OUT, CMD_OUT,
 * D0_OUT, CLK_MUX, CMD_MUX, D0_MUX, CDETECT, CD_IN, INT_IN, WP_IN.
 * Registers, not electrical waveforms. */
#define WIFI_SNAPSHOT_WORDS 24
static void wifi_snapshot(ULONG *words)
{
    static const ULONG offsets[] = {
        P4SD_CLKDIV, P4SD_CLKSRC, P4SD_CLKENA, P4SD_CTYPE, P4SD_RST_N,
        0x74, P4SD_STATUS, P4SD_CMD, P4SD_CMDARG, P4SD_RINTSTS
    };
    unsigned i;
    for (i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
        words[i] = wifi_read(P4_SDMMC_BASE + offsets[i]);
    words[10] = wifi_read(WIFI_GPIO_BASE + 0x20);
    words[11] = wifi_read(WIFI_GPIO_BASE + 0x3c);
    words[12] = wifi_read(WIFI_GPIO_BASE + 0x15c);
    words[13] = wifi_read(WIFI_GPIO_BASE + 0x160);
    words[14] = wifi_read(WIFI_GPIO_BASE + 0x558 + P4_BOARD_WIFI_CLK_GPIO * 4);
    words[15] = wifi_read(WIFI_GPIO_BASE + 0x558 + P4_BOARD_WIFI_CMD_GPIO * 4);
    words[16] = wifi_read(WIFI_GPIO_BASE + 0x558 + P4_BOARD_WIFI_D0_GPIO * 4);
    words[17] = wifi_read(WIFI_IOMUX_BASE + 4 + P4_BOARD_WIFI_CLK_GPIO * 4);
    words[18] = wifi_read(WIFI_IOMUX_BASE + 4 + P4_BOARD_WIFI_CMD_GPIO * 4);
    words[19] = wifi_read(WIFI_IOMUX_BASE + 4 + P4_BOARD_WIFI_D0_GPIO * 4);
    words[20] = wifi_read(P4_SDMMC_BASE + 0x50);
    words[21] = wifi_read(WIFI_GPIO_BASE + 0x354);
    words[22] = wifi_read(WIFI_GPIO_BASE + 0x35c);
    words[23] = wifi_read(WIFI_GPIO_BASE + 0x364);
}

static int wifi_budget(void *opaque)
{
    struct wifi_probe_context *context = opaque;
    return context->host->lock.ss_Owner == FindTask(NULL) &&
           context->host->generation == context->generation &&
#if P4_WIFI_HOSTED_OWNER
           (!context->scan_active ||
            (ULONG)(context->host->now_us() - context->scan_started) < 8000000UL) &&
#endif
           p4host_budget_ok(context->host);
}

static void wifi_yield(void *opaque)
{
    (void)opaque;
    /* One DOS tick is 20 ms: required after CMD0 as well as readiness polls.
     * Give the powered radio time to become ready. The shared aggregate
     * budget still caps the entire sequence; do not reset it per poll. */
    Delay(1);
}

#if P4_WIFI_SDIO_RESET_QUERY
/* Under command ownership, before another request can overwrite RESP0.
 * Keep rejected responses out of the host API's success-only payload fields.
 * No DMA, reset, allocation or UART operation in this observer. */
static void wifi_observe_rejected_r5(void *opaque,
    const struct P4HostCommand *request,
    enum P4HostCommandObservation observation,
    const struct P4HostCommandResult *outcome)
{
    struct wifi_probe_context *context = opaque;
    if (observation == P4HOST_OBSERVE_FINISH &&
        request->slot == P4_BOARD_WIFI_SLOT && request->index == 52 &&
        request->response_flags == MMC_RSP_R5 && !request->data &&
        !request->length && !request->writing &&
        outcome->started && outcome->status == P4HOST_COMMAND_CARD_ERROR &&
        (outcome->raw & P4SD_INT_CMD_DONE) &&
        !(outcome->raw & P4SD_INT_CMD_ERRORS))
    {
        context->rejected_r5 = wifi_read(P4_SDMMC_BASE + P4SD_RESP0);
        context->rejected_r5_valid = TRUE;
    }
}
#endif

/* Called only after the shared motor and generation/budget validation.
 * Hardware response timeout/CRC must be the only low command/data status
 * apart from CMD_DONE. Card errors, bus/DMA faults and refused/pre-start
 * requests remain unclassified failures. No rejected response is published. */
static int wifi_command_failure(const struct P4HostCommandResult *last)
{
    ULONG raw = last->raw & P4SD_INT_CMD_DATA_MASK;
    if (!last->started || last->idstatus ||
        last->injected_fault != P4HOST_FAULT_NONE)
        return 0;
    if (last->status == P4HOST_COMMAND_ERROR)
    {
        raw &= ~P4SD_INT_CMD_DONE;
        if (raw == P4SD_INT_RTO)
            return P4_SDIO_COMMAND_RESPONSE_TIMEOUT;
        if (raw == P4SD_INT_RCRC)
            return P4_SDIO_COMMAND_RESPONSE_CRC;
    }
    /* A started, unanswered command may hit the motor's polling deadline
     * without a peripheral RTO bit. Never tolerate pre-start/busy timeout. */
    if (last->status == P4HOST_COMMAND_TIMEOUT && raw == 0)
        return P4_SDIO_COMMAND_RESPONSE_TIMEOUT;
    return 0;
}

static int wifi_command(void *opaque, unsigned index, uint32_t argument,
                         enum p4_sdio_response_type response,
                         uint32_t error_mask, uint32_t *word)
{
    struct wifi_probe_context *context = opaque;
    struct P4HostCommand request;
    static const ULONG flags[] = {MMC_RSP_NONE, MMC_RSP_R4, MMC_RSP_R6,
                                  MMC_RSP_R1, MMC_RSP_R5};
    BOOL completed;
    if (!wifi_budget(context) || response > P4_SDIO_RESP_R5 ||
        response < P4_SDIO_RESP_NONE)
        return 0;
    p4host_zero(&request, sizeof(request));
    request.slot = P4_BOARD_WIFI_SLOT;
    request.generation = context->generation;
    request.index = index;
    request.argument = argument;
    request.response_flags = flags[response];
    request.response_error_mask = error_mask;
#if P4_WIFI_SDIO_RESET_QUERY
    if (index == 52)
    {
        request.observe = wifi_observe_rejected_r5;
        request.observe_context = context;
    }
#endif
    completed = context->host->command(context->host, &request, &context->last);
    if (!wifi_budget(context) || context->host->dma_faulted)
        return 0;
    if (!completed)
        return index == 52 && argument == UINT32_C(0x80000c08) &&
            response == P4_SDIO_RESP_R5 &&
            error_mask == P4_SDIO_PROBE_R5_ERROR_MASK ?
            wifi_command_failure(&context->last) : 0;
    *word = context->last.response[0];
    return 1;
}

#if P4_WIFI_SDIO_SETUP
/* CMD52 writes carry their byte in CMDARG, not a data-transfer phase.
 * wifi_command leaves request.writing/data/length zero accordingly. */
static int wifi_register_read(void *opaque, unsigned function,
                              uint32_t address, uint8_t *value)
{
    uint32_t argument, response;
    if (!value || !p4_sdio_cmd52(0, function, 0, address, 0, &argument) ||
        wifi_command(opaque, 52, argument, P4_SDIO_RESP_R5,
                      P4_SDIO_PROBE_R5_ERROR_MASK, &response) <= 0 ||
        (response & P4_SDIO_PROBE_R5_ERROR_MASK))
        return 0;
    *value = (uint8_t)response;
    return 1;
}

static int wifi_register_write(void *opaque, unsigned function,
                               uint32_t address, uint8_t value)
{
    uint32_t argument, response;
    return p4_sdio_cmd52(1, function, 0, address, value, &argument) &&
        wifi_command(opaque, 52, argument, P4_SDIO_RESP_R5,
                     P4_SDIO_PROBE_R5_ERROR_MASK, &response) > 0 &&
        !(response & P4_SDIO_PROBE_R5_ERROR_MASK);
}
#if P4_WIFI_SDIO_HIGH_SPEED_TEST
/* Enable high-speed at identification speed. CCCR 0x13 bit 0 is support,
 * bit 1 selects high speed. Keep other bits and the shared SD clock intact. */
static BOOL wifi_select_speed(struct wifi_probe_context *context, ULONG *target)
{
    UBYTE observed;
    if (!wifi_register_read(context, 0, 0x13, &context->saved_speed) ||
        context->saved_speed == 0xffu)
        return FALSE;
    if (!(context->saved_speed & 1u)) {
        *target = 20000000UL;
        return TRUE;
    }
    if (context->saved_speed & 2u) return TRUE;
    context->speed_written = TRUE;
    return wifi_register_write(context, 0, 0x13, context->saved_speed | 2u) &&
           wifi_register_read(context, 0, 0x13, &observed) &&
           observed == (context->saved_speed | 2u) && wifi_budget(context);
}

static BOOL wifi_restore_speed(struct wifi_probe_context *context)
{
    ULONG actual;
    UBYTE observed;
    if (!context->speed_written) return TRUE;
    return context->host->set_clock(context->host, P4_BOARD_WIFI_SLOT,
               P4_WIFI_SDIO_CLOCK_HZ, FALSE, &actual) &&
           wifi_register_write(context, 0, 0x13, context->saved_speed) &&
           wifi_register_read(context, 0, 0x13, &observed) &&
           observed == context->saved_speed;
}
#endif
#if P4_WIFI_SDIO_4BIT_TEST
#define WIFI_SDIO_CCCR_BUS_IF 0x07u
#define WIFI_SDIO_BUS_WIDTH_MASK 0x03u
#define WIFI_SDIO_BUS_WIDTH_4BIT 0x02u
static const unsigned wifi_wide_pins[] = {
    P4_BOARD_WIFI_D1_GPIO, P4_BOARD_WIFI_D2_GPIO, P4_BOARD_WIFI_D3_GPIO
};

/* CMD52 travels on CMD regardless of the configured data width. Change the
 * card first, verify its width field, then switch only host slot 1. */
static int wifi_set_four_bit(struct wifi_probe_context *context)
{
    UBYTE requested, observed;
    ULONG ctype;
    unsigned i;

    if (!wifi_register_read(context, 0, WIFI_SDIO_CCCR_BUS_IF,
                            &context->bus_if_original) ||
        (context->bus_if_original & WIFI_SDIO_BUS_WIDTH_MASK) != 0)
        return 0;
    requested = context->bus_if_original | WIFI_SDIO_BUS_WIDTH_4BIT;
    context->bus_if_written = TRUE; /* A lost response can follow a write. */
    if (!wifi_register_write(context, 0, WIFI_SDIO_CCCR_BUS_IF, requested) ||
        !wifi_register_read(context, 0, WIFI_SDIO_CCCR_BUS_IF, &observed) ||
        (observed & WIFI_SDIO_BUS_WIDTH_MASK) != WIFI_SDIO_BUS_WIDTH_4BIT ||
        !wifi_budget(context))
        return 0;
    for (i = 0; i < sizeof(wifi_wide_pins) / sizeof(wifi_wide_pins[0]); ++i) {
        const unsigned signal = i + 3u;
        const IPTR input_select = WIFI_GPIO_BASE + 0x158 + signal * 4;
        context->wide_input_select[i] = wifi_read(input_select);
        wifi_pin(wifi_wide_pins[i], TRUE, signal);
        wifi_write(input_select, wifi_wide_pins[i] | (1UL << 7));
    }
    context->wide_pins_configured = TRUE;
    ctype = wifi_read(P4_SDMMC_BASE + P4SD_CTYPE);
    ctype = (ctype & ~WIFI_CTYPE_8BIT_SLOT1) | WIFI_CTYPE_4BIT_SLOT1;
    wifi_write(P4_SDMMC_BASE + P4SD_CTYPE, ctype);
    return wifi_read(P4_SDMMC_BASE + P4SD_CTYPE) == ctype && wifi_budget(context);
}

static int wifi_restore_one_bit(struct wifi_probe_context *context)
{
    UBYTE observed;
    unsigned i;
    if (!context->bus_if_written)
        return 1;
    if (!wifi_register_write(context, 0, WIFI_SDIO_CCCR_BUS_IF,
                            context->bus_if_original) ||
        !wifi_register_read(context, 0, WIFI_SDIO_CCCR_BUS_IF, &observed) ||
        (observed & WIFI_SDIO_BUS_WIDTH_MASK) != 0 || !wifi_budget(context))
        return 0;
    wifi_write(P4_SDMMC_BASE + P4SD_CTYPE,
               wifi_read(P4_SDMMC_BASE + P4SD_CTYPE) &
                   ~(WIFI_CTYPE_4BIT_SLOT1 | WIFI_CTYPE_8BIT_SLOT1));
    if (context->wide_pins_configured) {
        for (i = 0; i < sizeof(wifi_wide_pins) / sizeof(wifi_wide_pins[0]); ++i) {
            wifi_pin(wifi_wide_pins[i], FALSE, 0);
            wifi_write(WIFI_GPIO_BASE + 0x158 + (i + 3u) * 4,
                       context->wide_input_select[i]);
        }
        context->wide_pins_configured = FALSE;
    }
    context->bus_if_written = FALSE;
    return 1;
}
#endif
#endif

#if P4_WIFI_HOSTED_INIT
/* All data phases use the same owned command motor as storage. Register
 * words use byte-mode4; FIFO uses the explicitly planned512-byte bus length.
 * The motor stages data in its permanent DMA bounce buffer; no stack DMA.
 * Failure does not retry a possibly consumed FIFO transaction. */
static int wifi_transfer(struct wifi_probe_context *context, ULONG argument,
                          UBYTE *data, ULONG length, ULONG block_size,
                          BOOL writing)
{
    struct P4HostCommand request;
    BOOL completed;
    if (!wifi_budget(context))
        return 0;
    p4host_zero(&request, sizeof(request));
    request.slot = P4_BOARD_WIFI_SLOT;
    request.generation = context->generation;
    request.index = 53;
    request.argument = argument;
    request.response_flags = MMC_RSP_R5;
    request.response_error_mask = P4_SDIO_PROBE_R5_ERROR_MASK;
    request.data = data;
    request.length = length;
    request.block_size = block_size;
    request.writing = writing;
#if P4_WIFI_HOSTED_OWNER && P4_WIFI_ASSOC_DIAGNOSTICS
    /* Register reads use the same command engine and a different address
     * range. Time them separately, with the controller already held. */
    ULONG address = (argument >> 9) & 0x1ffffu;
    BOOL payload = address >= P4_HOSTED_FIFO_END - P4_HOSTED_FIFO_BUS_MAX;
    ULONG started = context->host->now_us();
    if (payload) {
        if (!writing && context->dat1_observed) {
            context->dat1_to_fifo_us += started - context->dat1_observed_us;
            ++context->dat1_samples;
            context->dat1_observed = FALSE;
        }
    }
#endif
    completed = context->host->command(context->host, &request, &context->last);
#if P4_WIFI_HOSTED_OWNER && P4_WIFI_ASSOC_DIAGNOSTICS
    if (payload) {
        ULONG elapsed = context->host->now_us() - started;
        if (writing) ++context->fifo_writes;
        else ++context->fifo_reads;
        context->fifo_us += elapsed;
        if (elapsed > context->fifo_max_us) context->fifo_max_us = elapsed;
    } else {
        ++context->reg_ops;
        context->reg_us += context->host->now_us() - started;
        if (!writing && address == P4_HOSTED_TX_TOKEN_ADDRESS) ++context->tokens;
    }
#endif
    return completed && wifi_budget(context) && !context->host->dma_faulted;
}

static int wifi_word_read(void *opaque, uint32_t address, uint32_t *word)
{
    uint32_t argument;
    UBYTE bytes[4];
    if (!word || !p4_sdio_cmd53(0, 1, 0, 1, address, 4, 0, &argument) ||
        !wifi_transfer(opaque, argument, bytes, 4, 4, FALSE))
        return 0;
    *word = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
            ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    return 1;
}

#if P4_WIFI_HOSTED_OWNER
static uint32_t wifi_read_le32(const UBYTE *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int wifi_read_status_length(void *opaque, uint32_t *status, uint32_t *length)
{
    enum { length_offset = P4_HOSTED_OPEN_PACKET_LENGTH - P4_HOSTED_OPEN_INT_RAW };
    UBYTE snapshot[length_offset + 4];
    uint32_t argument;
    if (!p4_sdio_cmd53(0, 1, 0, 1, P4_HOSTED_OPEN_INT_RAW,
                        sizeof(snapshot), 0, &argument) ||
        !wifi_transfer(opaque, argument, snapshot, sizeof(snapshot),
                       sizeof(snapshot), FALSE))
        return 0;
    *status = wifi_read_le32(snapshot);
    *length = wifi_read_le32(snapshot + length_offset);
    return 1;
}
#endif

static int wifi_word_write(void *opaque, uint32_t address, uint32_t word)
{
    uint32_t argument;
    UBYTE bytes[4];
    bytes[0] = (UBYTE)word; bytes[1] = (UBYTE)(word >> 8);
    bytes[2] = (UBYTE)(word >> 16); bytes[3] = (UBYTE)(word >> 24);
    return p4_sdio_cmd53(1, 1, 0, 1, address, 4, 0, &argument) &&
        wifi_transfer(opaque, argument, bytes, 4, 4, TRUE);
}

static int wifi_fifo_read(void *opaque,
                          const struct p4_hosted_fifo_plan *plan,
                          uint8_t *buffer)
{
    uint32_t expected;
    /* Defense in depth at the runtime boundary: no write/other function or
     * arbitrary address supplied by the pure plan may reach the controller. */
    if (!plan || !buffer || !plan->logical_bytes ||
        plan->logical_bytes > P4_HOSTED_FIFO_BUS_MAX ||
        plan->bus_bytes != ((plan->logical_bytes + 511U) & ~UINT32_C(511)) ||
        !p4_sdio_cmd53(0, 1, 1, 1,
                       P4_HOSTED_FIFO_END - plan->logical_bytes,
                       plan->bus_bytes / 512U, 512, &expected) ||
        expected != plan->argument)
        return 0;
    return wifi_transfer(opaque, plan->argument, buffer, plan->bus_bytes,
                          512, FALSE);
}
#if P4_WIFI_HOSTED_REPLY
static int wifi_tx_session(void *opaque, uint32_t generation)
{
    struct wifi_probe_context *context = opaque;
    return generation == context->generation &&
        context->host->generation == generation &&
        context->host->lock.ss_Owner == FindTask(NULL) &&
        context->host->slot_clock[0] == context->peer_clock &&
        !context->host->dma_faulted;
}

/* Return authoritative motor facts, not merely a successful callback.
 * The motor has no partial-byte counter: full bus_bytes is justified only
 * by its complete DMA/data-over success contract. Started failures publish
 * zero completed bytes and must poison the FIFO; they are never retried. */
static int wifi_fifo_write(void *opaque,
                           const struct p4_hosted_fifo_plan *plan,
                           const uint8_t *buffer,
                           struct p4_hosted_tx_completion *completion)
{
    struct wifi_probe_context *context = opaque;
    struct P4HostCommand request;
    struct P4HostCommandResult outcome;
    uint32_t expected;
    BOOL completed;
    if (!plan || !buffer || !completion ||
        !plan->logical_bytes || plan->logical_bytes > 1536U ||
        plan->credits != 1U ||
        plan->bus_bytes != ((plan->logical_bytes + 511U) & ~UINT32_C(511)) ||
        !p4_sdio_cmd53(1, 1, 1, 1,
                       P4_HOSTED_FIFO_END - plan->logical_bytes,
                       plan->bus_bytes / 512U, 512, &expected) ||
        expected != plan->argument)
        return 0;
    p4host_zero(completion, sizeof(*completion));
    if (!wifi_tx_session(context, context->generation) || !wifi_budget(context))
        return 1; /* Known unstarted refusal, no stale prior command result. */
    p4host_zero(&request, sizeof(request));
    p4host_zero(&outcome, sizeof(outcome));
    request.slot = P4_BOARD_WIFI_SLOT;
    request.generation = context->generation;
    request.index = 53;
    request.argument = plan->argument;
    request.response_flags = MMC_RSP_R5;
    request.response_error_mask = P4_SDIO_PROBE_R5_ERROR_MASK;
    request.data = (UBYTE *)buffer; /* Motor stages writes into its bounce. */
    request.length = plan->bus_bytes;
    request.block_size = 512;
    request.writing = TRUE;
#if P4_WIFI_HOSTED_OWNER && P4_WIFI_ASSOC_DIAGNOSTICS
    ULONG started = context->host->now_us();
#endif
    completed = context->host->command(context->host, &request, &outcome);
#if P4_WIFI_HOSTED_OWNER && P4_WIFI_ASSOC_DIAGNOSTICS
    ULONG elapsed = context->host->now_us() - started;
    ++context->fifo_writes;
    if (completed && plan->logical_bytes >= 1000 && (buffer[0] & 15u) == P4_HOSTED_STA)
        wifi_tx_interval(&context->fifo_intervals, started);
    context->fifo_us += elapsed;
    if (elapsed > context->fifo_max_us) context->fifo_max_us = elapsed;
#endif
    context->last = outcome;
    /* Refuse malformed BOOL/result combinations as ambiguous facts. */
    if ((completed != FALSE && completed != TRUE) ||
        (outcome.started != FALSE && outcome.started != TRUE) ||
        (completed && (!outcome.started || outcome.status != P4HOST_COMMAND_OK)))
        return 0;
    completion->started = (unsigned)outcome.started;
    completion->success = completed &&
        wifi_tx_session(context, context->generation) && wifi_budget(context);
    completion->completed_bytes = completion->success ? plan->bus_bytes : 0;
    return 1;
}
#endif
#endif

#if P4_WIFI_HOSTED_OWNER
#define WIFI_REFRESH_FRAME_LIMIT 16u
#define WIFI_AP_QUERY_TIMEOUT_US 3000000UL
#define WIFI_AP_CHECK_TX_HEADROOM_US \
    (P4_HOSTED_OWNER_MAX_ACQUIRE_US + P4_HOSTED_OWNER_MAX_SLICE_US)

/* Stored with the heap-allocated owner, outside its task stack. */
struct wifi_refresh_frames {
    struct p4_hosted_owned_frame items[WIFI_REFRESH_FRAME_LIMIT];
    unsigned count;
#if P4_WIFI_ASSOC_DIAGNOSTICS
    unsigned overflow;
    unsigned checked_rx, checked_tx;
#endif
};

struct wifi_owner_control {
    struct wifi_refresh_frames refresh_frames;
    struct p4_hosted_owner_ops ops;
    struct p4_hosted_rx_ops rx_ops;
    struct p4_hosted_owner_result result;
    struct p4_hosted_mac mac;
    struct p4_hosted_tx_result frame_tx;
    struct p4_hosted_scan_count scan_count;
    struct p4_hosted_sta_ap_info ap_info;
    struct p4_hosted_sta_config sta_config;
    struct p4_wifi_scan_result scan_result;
    uint16_t scan_capacity;
    uint8_t request[256];
    uint32_t uid;
    int32_t status;
    uint8_t bt_command;
    struct p4_hosted_wifi_protocol wifi_protocol;
    unsigned association_reply_valid;
    unsigned init_attempted, start_attempted, startup_ok, cleanup_ok;
    ULONG discovery_state, discovery_nonce, discovery_token;
    struct p4_wifi_discovery_result discovery_result;
    struct p4_hosted_discovery_result discovery_decoded;
    uint8_t discovery_response[P4_HOSTED_RPC_MAX_SIZE];
    /* Owner-local transaction identity/accounting, never published as ABI. */
    ULONG ota_token, ota_generation, ota_image_size, ota_acknowledged_bytes;
    unsigned ota_begin_acknowledged, ota_closed, ota_engine_active;
};
struct wifi_device_runtime {
    struct wifi_probe_context *context;
    struct p4_hosted_owner *owner;
    struct wifi_owner_control *control;
    struct p4_hosted_fifo *fifo;
    const struct p4_hosted_tx_ops *tx;
    unsigned checksum;
    BOOL servicing;
    BOOL scanning;
    const struct p4_hosted_init *init;
};

/* The INIT event's capability bits say whether this C6 image carries HCI. */
static BOOL wifi_hci_firmware_has_bt(const struct P4WifiBase *base)
{
    const struct wifi_device_runtime *runtime = base->runtime;

    return runtime && runtime->init &&
           (runtime->init->capabilities & P4_HOSTED_INIT_CAP_BT_SDIO) != 0;
}

/* Separate lifetime lock: a SANA BeginIO caller can notify the owner while
 * it holds the unit lock. The owner never calls a client under this lock. */
static struct SignalSemaphore wifi_work_lock;
static struct Task *wifi_work_task;
static struct wifi_probe_context *wifi_work_context;
#if P4_WIFI_ASSOC_DIAGNOSTICS
static ULONG wifi_queue_started, wifi_queue_samples, wifi_queue_us, wifi_queue_max;
static BOOL wifi_queue_pending;
#endif

static void wifi_notify_work(struct P4WifiBase *base, ULONG queued_bytes)
{
    (void)base;
    (void)queued_bytes;
    if (!AttemptSemaphore(&wifi_work_lock)) return; /* timer fallback */
    if (wifi_work_task) {
#if P4_WIFI_ASSOC_DIAGNOSTICS
        ULONG now = wifi_work_context->host->now_us();
        if (queued_bytes >= 1000)
            wifi_tx_interval(&wifi_work_context->queue_intervals, now);
        if (!wifi_queue_pending) {
            wifi_queue_started = now;
            wifi_queue_pending = TRUE;
        }
#endif
        Signal(wifi_work_task, wifi_work_context->waiter.work_mask);
    }
    ReleaseSemaphore(&wifi_work_lock);
}

static BOOL wifi_may_send(struct P4WifiBase *base)
{
    struct wifi_device_runtime *runtime = base->runtime;
    return runtime && !runtime->owner->rx.throttled;
}

/* Resource lifetime, independent of owner runtime and requester stack. Never
 * copy working_result while RUNNING: only the owner writes it until DONE. */
struct wifi_ota_native_queue {
    struct SignalSemaphore lock;
    struct Task *requester;
    struct P4WifiBase *base;
    uint8_t *image;
    struct p4_wifi_ota_request request;
    uint32_t token, generation, acknowledged_bytes;
    enum p4_wifi_ota_job_state state;
    unsigned cancelled;
    struct p4_board_update_result working_result;
    /* Integer denylist spans only, never dereferenced after runtime teardown. */
    uintptr_t excluded_start[10];
    size_t excluded_size[10];
    /* Owner-only even without queue lock, never read by requesters. */
    unsigned engine_returned;
};
static struct wifi_ota_native_queue wifi_ota_queue;
struct wifi_ota_source_context {
    struct wifi_ota_native_queue *queue;
};
static int wifi_owner_acquire(void *, uint32_t);
static int wifi_owner_budget(void *, uint32_t);
static void wifi_owner_release(void *);
/* One association: preflight leave, CONFIG, CONNECT and one reconnect after
 * a dropped first connection (a failing SAE connect took 6.5 s, a
 * successful one about 2.5 s; measured 2026-12-08). */
#define P4_WIFI_ASSOC_BUDGET_US 12000000UL
/* Stop polling this early, so the closing Disconnect is never cut off. */
#define P4_WIFI_ASSOC_CLEANUP_RESERVE_US 500000UL
/* A reconnect is started only with at least this much budget left. */
#define P4_WIFI_ASSOC_RETRY_MIN_US 4000000UL

static ULONG wifi_owner_remaining(struct wifi_probe_context *, ULONG, ULONG);

static BOOL wifi_device_send(struct P4WifiBase *base,
                             const UBYTE *bytes, ULONG size)
{
    struct wifi_device_runtime *runtime;
    struct p4_hosted_frame frame;
    size_t written = 0;
    BOOL checking;
    int sent = 0;
    if (!base || !base->ready || !base->associated || !base->runtime ||
        (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
         base->maintenance_state != P4_WIFI_MAINT_RELEASED) ||
        base->owner_task != FindTask(NULL) || !bytes || size < 14 || size > 1518)
        return FALSE;
    runtime = base->runtime;
    if (!runtime->servicing || runtime->scanning ||
        runtime->owner->poisoned || runtime->fifo->poisoned)
        return FALSE;
    checking = runtime->owner->pending_active;
    if (checking) {
        if (runtime->owner->pending_request_id != 294u ||
            base->link_state != P4_WIFI_LINK_CHECKING ||
            wifi_owner_remaining(runtime->context,
                runtime->context->link_query_started, WIFI_AP_QUERY_TIMEOUT_US) <
                    WIFI_AP_CHECK_TX_HEADROOM_US)
            return FALSE;
    }
    p4host_zero(&frame, sizeof(frame));
    frame.interface_type = P4_HOSTED_STA;
    frame.payload = bytes;
    frame.payload_size = size;
    if (!p4_hosted_encode(runtime->owner->wire,
            sizeof(runtime->owner->wire), runtime->checksum, &frame, &written))
        return FALSE;
    if (wifi_owner_acquire(runtime->context, P4_HOSTED_OWNER_MAX_ACQUIRE_US)) {
        if (wifi_owner_budget(runtime->context, P4_HOSTED_OWNER_MAX_SLICE_US)) {
            p4host_zero(&runtime->control->frame_tx,
                        sizeof(runtime->control->frame_tx));
            sent = (checking ? p4_hosted_tx_try_send : p4_hosted_tx_send)(runtime->fifo,
                runtime->context->generation, runtime->tx,
                runtime->owner->wire, sizeof(runtime->owner->wire), written,
                runtime->checksum, &runtime->control->frame_tx);
        }
        wifi_owner_release(runtime->context);
    }
    p4host_zero(runtime->owner->wire, sizeof(runtime->owner->wire));
#if P4_WIFI_ASSOC_DIAGNOSTICS
    if (sent && checking)
        ++runtime->control->refresh_frames.checked_tx;
#endif
    if (runtime->fifo->poisoned) {
        const struct p4_hosted_tx_result *result = &runtime->control->frame_tx;
        /* Cancellation retires the transport. The next owner poll can fail
         * preflight without updating its independent result object. */
        bug("[WiFi] terminal TX error=%u stage=%u checking=%u polls=%u "
            "token_valid=%u token=%u write=%u reported=%u started=%u bytes=%u\n",
            (unsigned)result->error, (unsigned)result->stage, (unsigned)checking,
            result->polls, result->token_valid, result->token, result->write_called,
            result->completion_reported, result->completion.started,
            result->completion.completed_bytes);
        if (result->completion_reported && result->completion.started) {
            const struct P4HostCommandResult *last = &runtime->context->last;
            bug("[WiFi] terminal TX command status=%u raw=%08lx id=%08lx\n",
                (unsigned)last->status, last->raw, last->idstatus);
        }
        p4_hosted_owner_cancel(runtime->owner, runtime->fifo,
                               runtime->context->generation);
    }
    return sent ? TRUE : FALSE;
}

static BOOL wifi_device_hci_send(struct P4WifiBase *base, UBYTE h4_type,
                                 const UBYTE *body, ULONG length)
{
    struct wifi_device_runtime *runtime;
    struct p4_hosted_frame frame;
    size_t written = 0;
    int sent = 0;
    if (!base || !wifi_hci_transport_up(base) ||
        base->owner_task != FindTask(NULL) || !body || length == 0 ||
        length > P4_HOSTED_FRAME_MAX - P4_HOSTED_HEADER_SIZE ||
        (h4_type != P4_HOSTED_H4_COMMAND && h4_type != P4_HOSTED_H4_ACL &&
         h4_type != P4_HOSTED_H4_ISO))
        return FALSE;
    runtime = base->runtime;
    /* An RPC exchange owns the transport until its reply; try again later. */
    if (!runtime->servicing || runtime->scanning ||
        runtime->owner->poisoned || runtime->fifo->poisoned ||
        runtime->owner->pending_active)
        return FALSE;
    p4host_zero(&frame, sizeof(frame));
    frame.interface_type = P4_HOSTED_HCI;
    frame.packet_type = h4_type;
    frame.payload = body;
    frame.payload_size = length;
    if (!p4_hosted_encode(runtime->owner->wire,
            sizeof(runtime->owner->wire), runtime->checksum, &frame, &written))
        return FALSE;
    if (wifi_owner_acquire(runtime->context, P4_HOSTED_OWNER_MAX_ACQUIRE_US)) {
        if (wifi_owner_budget(runtime->context, P4_HOSTED_OWNER_MAX_SLICE_US)) {
            p4host_zero(&runtime->control->frame_tx,
                        sizeof(runtime->control->frame_tx));
            sent = p4_hosted_tx_send(runtime->fifo,
                runtime->context->generation, runtime->tx,
                runtime->owner->wire, sizeof(runtime->owner->wire), written,
                runtime->checksum, &runtime->control->frame_tx);
        }
        wifi_owner_release(runtime->context);
    }
    p4host_zero(runtime->owner->wire, sizeof(runtime->owner->wire));
    if (runtime->fifo->poisoned) {
        const struct p4_hosted_tx_result *result = &runtime->control->frame_tx;
        bug("[WiFi] terminal HCI TX error=%u stage=%u polls=%u\n",
            (unsigned)result->error, (unsigned)result->stage, result->polls);
        p4_hosted_owner_cancel(runtime->owner, runtime->fifo,
                               runtime->context->generation);
    }
    return sent ? TRUE : FALSE;
}
struct wifi_owner_storage {
    struct p4_hosted_owner owner;
    struct wifi_owner_control control;
};

static uint32_t wifi_owner_now(void *opaque)
{
    struct wifi_probe_context *context = opaque;
    return context->host->now_us();
}

static int wifi_owner_acquire(void *opaque, uint32_t wait_us)
{
    struct wifi_probe_context *context = opaque;
    return context->host->acquire(context->host, wait_us) ? 1 : 0;
}


static int wifi_owner_budget(void *opaque, uint32_t usec)
{
    struct wifi_probe_context *context = opaque;
    if (context->scan_active) {
        ULONG elapsed = context->host->now_us() - context->scan_started;
        if (elapsed >= 8000000UL)
            return 0;
        if (usec > 8000000UL - elapsed)
            usec = 8000000UL - elapsed;
    }
    if (context->association_active) {
        ULONG remaining = wifi_owner_remaining(context,
            context->association_started, P4_WIFI_ASSOC_BUDGET_US);
        if (!remaining)
            return 0;
        if (usec > remaining)
            usec = remaining;
    }
    return wifi_tx_session(context, context->generation) &&
        context->host->set_budget(context->host, usec);
}

static void wifi_owner_release(void *opaque)
{
    struct wifi_probe_context *context = opaque;
    context->host->release(context->host); /* Also ends this slice's budget. */
}

static int wifi_owner_stopping(void *opaque)
{
    struct wifi_probe_context *context = opaque;
    if (context->association_active &&
        ((!wifi_owner_remaining(context, context->association_started, P4_WIFI_ASSOC_BUDGET_US)) ||
         (context->host->lock.ss_Owner != FindTask(NULL) &&
          !context->association_exchanging && context->association_cancel &&
          context->association_cancel->cancelled &&
          context->association_cancel->cancelled(context->association_cancel->context))))
        return 1;
    return (context->scan_active &&
            (ULONG)(context->host->now_us() - context->scan_started) >= 8000000UL) ||
        (!context->owner_cleanup && !!(SetSignal(0, 0) & SIGBREAKF_CTRL_C));
}

static int wifi_owner_event(void *opaque,
                            const struct p4_hosted_inbox_item *item)
{
    struct wifi_probe_context *context = opaque;
    struct p4_hosted_rpc rpc;
    BOOL lifecycle = FALSE;
    BOOL recheck = FALSE;
    if (!item)
        return 0;
    rpc.msg_type = item->msg_type;
    rpc.msg_id = item->msg_id;
    rpc.uid = item->uid;
    rpc.payload = item->payload;
    rpc.payload_size = item->payload_size;
    if (item->msg_id == 769u || item->msg_id == 770u ||
        item->msg_id == 771u || item->msg_id == 772u || item->msg_id == 774u) {
        struct p4_hosted_aux_event event;
        if (!p4_hosted_aux_event_decode(&rpc, &event))
            return 0;
        if (item->msg_id == 769u) {
            /* Startup marker, not INIT capability TLVs or a restart proof.
             * Once ready, or after a duplicate marker, retire the session. */
            if (context->owner_started || context->owner_init_seen)
                return 0;
            context->owner_init_seen = TRUE;
        } else if (item->msg_id == 771u || item->msg_id == 772u) {
            /* STA-only mode: SoftAP notifications are not link authority. */
            return 0;
        }
        /* Heartbeat and scan completion are validated diagnostics only.
         * Heartbeat is not configured; blocking scan RPC completion, not
         * an unsolicited UID0 scan_id, owns the scan operation. */
    } else if (item->msg_id != 773u && item->msg_id != 775u &&
               item->msg_id != 776u) {
        return 0;
    }
    if (item->msg_id == 773u || item->msg_id == 775u || item->msg_id == 776u) {
        if (item->msg_id == 773u) {
            struct p4_hosted_wifi_event event;
            if (!p4_hosted_association_wifi_event(&rpc, &event))
                return 0;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
            bug("[WiFiHint] id=%u g=%u st=%ld\n",
                (unsigned)event.event_id, (unsigned)context->generation,
                (long)event.status);
#endif
            if (event.status)
                return 0;
            /* Explicit STA-only policy for the pinned IDF event space.
             * WPS/SoftAP/NAN and dedicated events in a generic wrapper are
             * unsupported, not new authority. Future IDs must be reviewed. */
            switch (event.event_id) {
            case 0: case 2: case 3: case 6:
            case 18: case 19: case 20: case 21: case 22:
            case 28: case 29: case 30: case 31: case 32: case 33: case 34:
            case 43: case 44:
                break;
            default:
                return 0;
            }
            /* The peer discards old/new authmode in generic EVENT773.
             * Neither the previous connected event nor AP BSS metadata can
             * preserve negotiated security after this notification. Refuse
             * dispatch so the existing owner retirement clears both pending
             * association and accepted link; require a fresh operation. */
            if (event.event_id == P4_HOSTED_WIFI_EVENT_STA_AUTHMODE_CHANGE)
                return 0;
            recheck = event.event_id == P4_HOSTED_WIFI_EVENT_STA_BEACON_TIMEOUT ||
                      event.event_id == P4_HOSTED_WIFI_EVENT_HOME_CHANNEL_CHANGE;
            if (recheck && context->association_active) {
                if (event.event_id == P4_HOSTED_WIFI_EVENT_STA_BEACON_TIMEOUT)
                    return 0;
                /* A channel change can be part of joining the selected AP.
                 * Invalidate the query without advancing the link event. */
                context->association_ap_query_stale = TRUE;
            }
            lifecycle = event.event_id == P4_HOSTED_WIFI_EVENT_STA_START ||
                        event.event_id == P4_HOSTED_WIFI_EVENT_STA_STOP;
        }
    }
    if (lifecycle || recheck || item->msg_id == 775u || item->msg_id == 776u) {
        if (!recheck && !p4_hosted_link_observe(&context->link_observation,
                                    context->generation, &rpc)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
            ULONG di;
            bug("[WiFiEventDrop] id=%u uid=%u n=%u:", (unsigned)item->msg_id,
                (unsigned)item->uid, (unsigned)item->payload_size);
            for (di = 0; di < item->payload_size && di < 96; ++di)
                bug(" %02x", (unsigned)((const UBYTE *)item->payload)[di]);
            bug("\n");
#endif
            return 0;
        }
        if (!recheck && context->link_observation.kind == P4_HOSTED_LINK_DOWN)
            context->peer_connect_outstanding = FALSE;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        if (!recheck)
            bug("[WiFiEvent] id=%u g=%u rev=%u k=%u st=%ld reason=%u\n",
                (unsigned)item->msg_id, (unsigned)context->generation,
                (unsigned)context->link_observation.revision,
                (unsigned)context->link_observation.kind,
                (long)context->link_observation.status,
                (unsigned)context->link_observation.reason);
#endif
        /* No channel/RSSI detail survives generic773. Suspend traffic and
         * force a current-AP query, without inventing disconnect/connected
         * events or changing the previously negotiated security observation.
         * Typed refresh still requires exact accepted identity and mode. */
        context->refresh_frames = NULL;
        if (recheck)
            context->link_query_revision = ~context->link_observation.revision;
        p4host_zero(&context->link_snapshot, sizeof(context->link_snapshot));
        context->link_snapshot_matches_hint = FALSE;
        /* Any link hint or station transition invalidates acceptance until queried
         * again by an active association operation. Never infer CONNECT here. */
        ObtainSemaphore(&wifi_resource_base->client_lock);
        wifi_resource_base->associated = FALSE;
        wifi_resource_base->link_state = P4_WIFI_LINK_UNKNOWN;
        p4host_zero(&wifi_resource_base->observed_ap,
                    sizeof(wifi_resource_base->observed_ap));
        p4host_zero(&wifi_resource_base->confirmed_ap,
                    sizeof(wifi_resource_base->confirmed_ap));
        ReleaseSemaphore(&wifi_resource_base->client_lock);
    }
    /* Own typed metadata only. Uncorrelated UP_HINT cannot publish CONNECT;
     * no borrowed payload outlives this callback. Malformed link/lifecycle events
     * cause the owner's existing dispatch-failure retirement. */
    ++context->owner_events;
    context->owner_last_event = item->msg_id;
    return 1;
}

/* Packets without an attached, ready HCI client are dropped: a host stack
 * starts every session with HCI_Reset and needs nothing older. */
static int wifi_owner_hci(void *opaque, const uint8_t *bytes, size_t size)
{
    struct P4WifiBase *base = wifi_resource_base;
    (void)opaque;
    ObtainSemaphore(&base->client_lock);
    if (wifi_hci_transport_up(base) && base->hci_client && base->hci_callbacks)
        base->hci_callbacks->packet(base->hci_client, bytes, (ULONG)size);
    ReleaseSemaphore(&base->client_lock);
    return 1;
}

static int wifi_owner_frame(void *opaque, const uint8_t *bytes, size_t size)
{
    struct P4WifiBase *base = wifi_resource_base;
    int consumed = 1;
    struct wifi_probe_context *context = opaque;
    struct wifi_refresh_frames *held = context->refresh_frames;
    struct wifi_device_runtime *runtime;
    /* No attached client means an administratively unopened interface. Drop
     * unclaimed frames without fabricating a receive completion or link-up. */
    ObtainSemaphore(&base->client_lock);
    runtime = base->runtime;
    if (base->ready && base->associated && base->client && base->callbacks &&
        /* RX drains the response before the frames in a batch. Let the AP
         * decoder validate that response before releasing its batch's data. */
        (base->link_state != P4_WIFI_LINK_CHECKING ||
         (runtime && runtime->owner->pending_active)) &&
        (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
         base->maintenance_state == P4_WIFI_MAINT_RELEASED)) {
        consumed = base->callbacks->frame(base->client, bytes, (ULONG)size);
#if P4_WIFI_ASSOC_DIAGNOSTICS
        if (held) ++held->checked_rx;
#endif
    } else if (held && size >= P4_HOSTED_ETHERNET_HEADER_SIZE &&
             size <= P4_HOSTED_ETHERNET_FRAME_MAX) {
        if (held->count < WIFI_REFRESH_FRAME_LIMIT) {
            struct p4_hosted_owned_frame *frame = &held->items[held->count++];
            frame->size = size;
            CopyMem(bytes, frame->bytes, size);
        }
#if P4_WIFI_ASSOC_DIAGNOSTICS
        else
            ++held->overflow;
#endif
    }
    ReleaseSemaphore(&base->client_lock);
    return consumed;
}

static ULONG wifi_owner_remaining(struct wifi_probe_context *context,
                                  ULONG started, ULONG limit)
{
    ULONG elapsed = context->host->now_us() - started;
    return elapsed < limit ? limit - elapsed : 0;
}

/* Remaining association budget, capped to what a single exchange accepts. */
static ULONG wifi_assoc_remaining(struct wifi_probe_context *context,
                                  ULONG started)
{
    ULONG remaining = wifi_owner_remaining(context, started,
                                           P4_WIFI_ASSOC_BUDGET_US);
    return remaining < P4_HOSTED_OWNER_MAX_EXCHANGE_US ?
        remaining : P4_HOSTED_OWNER_MAX_EXCHANGE_US;
}

#if P4_WIFI_ASSOC_DIAGNOSTICS
static void wifi_work_observed(struct wifi_probe_context *context)
{
    ObtainSemaphore(&wifi_work_lock);
    if (wifi_queue_pending) {
        ULONG elapsed = context->host->now_us() - wifi_queue_started;
        wifi_queue_pending = FALSE;
        ++wifi_queue_samples;
        wifi_queue_us += elapsed;
        if (elapsed > wifi_queue_max) wifi_queue_max = elapsed;
    }
    ReleaseSemaphore(&wifi_work_lock);
}
#endif

static void wifi_runtime_wait(struct wifi_probe_context *context, BOOL data_active)
{
    struct wifi_owner_waiter *w = &context->waiter;
    struct wifi_device_runtime *runtime = wifi_resource_base->runtime;
    ULONG signals;
#if P4_WIFI_ASSOC_DIAGNOSTICS
    /* Drop a status-only wake before attributing a later FIFO read to it. */
    context->dat1_observed = FALSE;
#endif
    if (!w->timer || !data_active || !runtime) {
        wifi_yield(context);
        return;
    }
    /* Coalesced card interrupts may leave bytes behind after the packet ACK.
     * Drain a bounded sequence. Give other tasks an execution window even
     * when the C6 continuously advertises data or a pin remains asserted. */
    if (context->immediate_wakes >= 4) {
        signals = wifi_waiter_sleep(w, w->work_mask, 1000);
        context->immediate_wakes = 0;
    } else if (runtime->owner->rx.recheck) {
        ++context->immediate_wakes;
        return;
    } else {
        ULONG irq = context->dat1_mask;
        if (irq) {
            SetSignal(0, irq);
            if (!p4_wifi_dat1_arm(&context->dat1)) irq = 0;
        }
        if (irq && p4_wifi_dat1_pending(&context->dat1)) {
            signals = irq;
            ++context->immediate_wakes;
        } else {
            signals = wifi_waiter_sleep(w, w->work_mask | irq, 20000);
            context->immediate_wakes = 0;
        }
        /* Only the owner can issue slot-1 transfers. Mask the pin before
         * returning, including in 4-bit mode where D1 also carries data. */
        if (context->dat1_mask) {
            p4_wifi_dat1_disarm(&context->dat1);
            if (p4_wifi_dat1_take(&context->dat1)) signals |= irq;
        }
        if (irq && (signals & irq)) {
            ++context->dat1_wakes;
#if P4_WIFI_ASSOC_DIAGNOSTICS
            context->dat1_observed_us = context->host->now_us();
            context->dat1_observed = TRUE;
#endif
        }
    }
    if (signals & w->work_mask) ++context->work_wakes;
    if (!(signals & (w->work_mask | context->dat1_mask | SIGBREAKF_CTRL_C)))
        ++context->timed_wakes;
}

/* A periodic query and Ethernet TX share the same owner and FIFO. At this
 * point the RPC has already written its request and released the SDMMC
 * semaphore. Allow one data-only service turn before the next receive poll. */
static void wifi_owner_wait(void *opaque)
{
    struct wifi_probe_context *context = opaque;
    struct P4WifiBase *base = wifi_resource_base;
    struct wifi_device_runtime *runtime = base->runtime;

    if (runtime && base->link_state == P4_WIFI_LINK_CHECKING &&
        base->ready && base->associated && base->client && base->callbacks &&
        runtime->owner->pending_active && runtime->owner->pending_request_id == 294u &&
        (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
         base->maintenance_state == P4_WIFI_MAINT_RELEASED) &&
        !wifi_owner_stopping(context) &&
        wifi_owner_remaining(context, context->link_query_started,
            WIFI_AP_QUERY_TIMEOUT_US) >= WIFI_AP_CHECK_TX_HEADROOM_US) {
#if P4_WIFI_ASSOC_DIAGNOSTICS
        wifi_work_observed(context);
#endif
        runtime->servicing = TRUE;
        base->callbacks->service(base->client, base);
        runtime->servicing = FALSE;
    }
    wifi_runtime_wait(context, base->associated && base->link_state == P4_WIFI_LINK_CHECKING);
}

/* A wrapper may reserve before encoding, while owner_exchange can still
 * refuse its own preflight without consuming anything. Retire that exact
 * reservation only when no TX was submitted and both live objects still
 * describe the same healthy generation. Any uncertain or replaced state is
 * left for the matching session's terminal cleanup. */
static int wifi_owner_finish_unsubmitted_reservation(
    struct p4_hosted_owner *owner, struct p4_hosted_fifo *fifo,
    uint32_t generation, uint32_t uid, uint32_t request_id,
    unsigned submitted)
{
    if (submitted != 0u || !owner || !fifo || generation == 0u || uid == 0u ||
        owner->initialized != 1u || owner->poisoned != 0u ||
        owner->generation != generation ||
        owner->rx.initialized != 1u || owner->rx.poisoned != 0u ||
        owner->rx.generation != generation ||
        owner->rx.assembly.initialized != 1u ||
        owner->rx.assembly.poisoned != 0u ||
        owner->rx.assembly.generation != generation ||
        owner->rx.inbox.initialized != 1u || owner->rx.inbox.poisoned != 0u ||
        owner->rx.inbox.generation != generation ||
        owner->rx.inbox.count > P4_HOSTED_INBOX_CAPACITY ||
        owner->rx.inbox.head >= P4_HOSTED_INBOX_CAPACITY ||
        owner->rx.frames.initialized != 1u || owner->rx.frames.poisoned != 0u ||
        owner->rx.frames.generation != generation ||
        owner->rx.frames.count > P4_HOSTED_FRAME_QUEUE_CAPACITY ||
        owner->rx.frames.head >= P4_HOSTED_FRAME_QUEUE_CAPACITY ||
        owner->partial_active > 1u || owner->pending_active != 0u ||
        owner->partial_active != !!owner->rx.assembly.fragments ||
        owner->pending_uid != 0u || owner->pending_request_id != 0u ||
        fifo->initialized != 1u || fifo->generation != generation ||
        fifo->busy != 0u || fifo->poisoned != 0u ||
        fifo->pending_write > 1u || fifo->rx_consumed > P4_HOSTED_RX_MASK ||
        fifo->tx_sent > P4_HOSTED_TX_MASK ||
        fifo->pool_limit > P4_HOSTED_TX_MASK ||
        owner->ids.initialized != 1u || owner->ids.retired != 0u ||
        owner->ids.generation != generation || owner->ids.active_uid != uid ||
        owner->ids.active_request_id != request_id)
        return 0;

    return p4_hosted_request_ids_finish(&owner->ids, generation, uid,
                                        request_id);
}


static int wifi_owner_request(struct wifi_probe_context *context,
    struct p4_hosted_owner *owner, struct wifi_owner_control *control,
    struct p4_hosted_fifo *fifo, unsigned checksum, uint32_t id,
    ULONG remaining)
{
    struct p4_hosted_rpc rpc;
    size_t written = 0;
    int encoded, exchanged;
    control->association_reply_valid = 0;
    if (!remaining || !p4_hosted_request_ids_reserve(&owner->ids,
            context->generation, id, &control->uid))
        return 0;
    if (id == 278u)
        encoded = p4_hosted_wifi_init_request(control->uid,
            &wifi_reference_profile, control->request,
            sizeof(control->request), &written);
    else if (id == 260u)
        encoded = p4_hosted_wifi_set_mode_request(control->uid, 1,
            control->request, sizeof(control->request), &written);
    else if (id == 297u)
        encoded = p4_hosted_wifi_set_sta_protocol_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 298u)
        encoded = p4_hosted_wifi_get_sta_protocol_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 257u)
        encoded = p4_hosted_mac_request(control->uid, control->request,
            sizeof(control->request), &written);
    else if (id == 286u)
        encoded = p4_hosted_scan_start_request(control->uid, 1,
            control->request, sizeof(control->request), &written);
    else if (id == 287u)
        encoded = p4_hosted_scan_stop_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 288u)
        encoded = p4_hosted_scan_num_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 289u)
        encoded = p4_hosted_scan_records_request(control->uid,
            control->scan_capacity, control->request,
            sizeof(control->request), &written);
    else if (id == 294u)
        encoded = p4_hosted_sta_ap_info_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 270u)
        encoded = p4_hosted_wifi_set_ps_none_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 313u)
        encoded = p4_hosted_wifi_set_storage_ram_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 284u)
        encoded = p4_hosted_association_set_config_request(control->uid,
            &control->sta_config, control->request, sizeof(control->request), &written);
    else if (id == 282u)
        encoded = p4_hosted_association_connect_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == 283u)
        encoded = p4_hosted_association_disconnect_request(control->uid,
            control->request, sizeof(control->request), &written);
    else if (id == P4_HOSTED_FEATURE_CONTROL_REQUEST)
        encoded = p4_hosted_bt_feature_request(control->uid,
            control->bt_command, control->request,
            sizeof(control->request), &written);
    else
        encoded = p4_hosted_wifi_simple_request(id, control->uid,
            control->request, sizeof(control->request), &written);
    if (!encoded) {
        p4host_zero(control->request, sizeof(control->request));
        p4_hosted_request_ids_finish(&owner->ids, context->generation,
                                     control->uid, id);
        return 0;
    }
    /* Conservatively mark mutating attempts even if their TX later refuses.
     * Ambiguous poisoned sessions are never resurrected for cleanup RPCs. */
    if (id == 278u) control->init_attempted = 1;
    if (id == 280u) control->start_attempted = 1;
    p4host_zero(&control->result, sizeof(control->result));
    /* A caller cancellation invalidates publication immediately, but an
     * already selected RPC drains its correlated reply within the existing
     * deadline. Abandoning a submitted reply would unnecessarily poison the
     * whole session and prevent the next selection from reconnecting. */
    context->association_exchanging = TRUE;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    if (id == 282u || id == 283u)
        bug("[WiFiRPC] p=1 id=%u u=%u us=%u\n", (unsigned)id,
            (unsigned)control->uid, (unsigned)wifi_owner_now(context));
#endif
    exchanged = p4_hosted_owner_exchange(owner, fifo, &control->ops,
        context->generation, checksum, control->request, written,
        remaining, &control->result);
    context->association_exchanging = FALSE;
    p4host_zero(control->request, sizeof(control->request));
    if (!exchanged) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        if (id == 282u || id == 283u)
            bug("[WiFiRPC] p=2 id=%u u=%u us=%u sub=%u v=0 st=-1\n",
                (unsigned)id, (unsigned)control->uid,
                (unsigned)wifi_owner_now(context),
                (unsigned)control->result.submitted);
#endif
        (void)wifi_owner_finish_unsubmitted_reservation(owner, fifo,
            context->generation, control->uid, id,
            control->result.submitted);
        return 0;
    }
    rpc.msg_type = owner->reply.msg_type;
    rpc.msg_id = owner->reply.msg_id;
    rpc.uid = owner->reply.uid;
    rpc.payload = owner->reply.payload;
    rpc.payload_size = owner->reply.payload_size;
    if (id == 282u || id == 283u || id == 284u) {
        if (!p4_hosted_association_status_response(&rpc, id, control->uid,
                                                  &control->status)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
            if (id == 282u || id == 283u)
                bug("[WiFiRPC] p=2 id=%u u=%u us=%u sub=%u v=0 st=-1\n",
                    (unsigned)id, (unsigned)control->uid,
                    (unsigned)wifi_owner_now(context),
                    (unsigned)control->result.submitted);
#endif
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        control->association_reply_valid = 1;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        if (id == 282u || id == 283u)
            bug("[WiFiRPC] p=2 id=%u u=%u us=%u sub=%u v=1 st=%ld\n",
                (unsigned)id, (unsigned)control->uid,
                (unsigned)wifi_owner_now(context),
                (unsigned)control->result.submitted, (long)control->status);
#endif
        return control->status == 0;
    }
    if (id == 298u) {
        if (!p4_hosted_wifi_get_sta_protocol_response(&rpc, control->uid,
                                                       &control->wifi_protocol)) {
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        control->status = control->wifi_protocol.status;
        return control->status == 0;
    }
    if (id == 294u) {
        if (!p4_hosted_sta_ap_info_response(&rpc, control->uid,
                                            &control->ap_info)) {
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        /* A decoded remote error is a completed query, not transport loss
         * or proof of disconnection. The caller must inspect status. */
        control->association_reply_valid = 1;
        return 1;
    }
    if (id == 257u) {
        if (!p4_hosted_mac_response(&rpc, control->uid, &control->mac) ||
            (control->mac.status == 0 && !control->mac.valid_mac)) {
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        return control->mac.status == 0;
    }
    if (id == 288u) {
        if (!p4_hosted_scan_num_response(&rpc, control->uid,
                                        &control->scan_count)) {
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        return control->scan_count.status == 0;
    }
    if (id == 289u) {
        if (!p4_hosted_scan_records_response(&rpc, control->uid,
                control->scan_capacity, &control->scan_result.aps) ||
            (control->scan_result.aps.status == 0 &&
             control->scan_result.aps.number != control->scan_capacity)) {
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        return control->scan_result.aps.status == 0;
    }
    if (id == 286u || id == 287u) {
        if (!p4_hosted_scan_status_response(&rpc, id, control->uid,
                                           &control->status)) {
            p4_hosted_owner_cancel(owner, fifo, context->generation);
            return 0;
        }
        return control->status == 0;
    }
    if (!p4_hosted_wifi_status_response(&rpc, id, control->uid,
                                       &control->status)) {
        p4_hosted_owner_cancel(owner, fifo, context->generation);
        return 0;
    }
    return control->status == 0;
}

/* One Bluetooth FeatureControl exchange; TRUE when the C6 reports success. */
static BOOL wifi_owner_bt_command(struct wifi_device_runtime *runtime,
                                  uint8_t command)
{
    runtime->control->bt_command = command;
    return wifi_owner_request(runtime->context, runtime->owner,
        runtime->control, runtime->fifo, runtime->checksum,
        P4_HOSTED_FEATURE_CONTROL_REQUEST, 2000000UL) != 0;
}

/* Owner task, caller holds client_lock. Turns the C6 Bluetooth controller on
 * while an HCI client is attached and off once none is. Runs only between
 * RPC exchanges, so it never interleaves with a Wi-Fi request. */
static void wifi_owner_bt_service(struct P4WifiBase *base,
                                  struct wifi_device_runtime *runtime)
{
    BOOL wanted = base->hci_client && base->hci_callbacks;

    if (!wifi_hci_link_up(base) ||
        (wanted ? base->hci_bt_state != P4_WIFI_BT_OFF
                : base->hci_bt_state != P4_WIFI_BT_ON) ||
        runtime->owner->pending_active || runtime->owner->ids.active_uid ||
        runtime->owner->partial_active || runtime->fifo->busy)
        return;
    if (!wanted) {
        if (!wifi_owner_bt_command(runtime, P4_HOSTED_BT_COMMAND_DISABLE))
            bug("[BT] controller disable failed status=%ld\n",
                (long)runtime->control->status);
        base->hci_bt_state = P4_WIFI_BT_OFF;
        return;
    }
    if (!wifi_owner_bt_command(runtime, P4_HOSTED_BT_COMMAND_INIT) ||
        !wifi_owner_bt_command(runtime, P4_HOSTED_BT_COMMAND_ENABLE)) {
        bug("[BT] controller enable failed status=%ld\n",
            (long)runtime->control->status);
        base->hci_bt_state = P4_WIFI_BT_FAILED;
        base->hci_callbacks->stopped(base->hci_client);
        return;
    }
    base->hci_bt_state = P4_WIFI_BT_ON;
    bug("[BT] controller enabled\n");
    base->hci_callbacks->ready(base->hci_client);
}

#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
static void wifi_owner_log_link_snapshot(struct wifi_probe_context *context,
    struct wifi_owner_control *control, ULONG generation, ULONG revision,
    ULONG events_before)
{
    LONG status = (LONG)control->ap_info.status;
    ULONG revision_after = context->link_observation.revision;
    ULONG events = context->owner_events - events_before;
    ULONG last_event = context->owner_last_event;
    ULONG kind = context->link_observation.kind;
    ULONG reason = context->link_observation.reason;

    if (context->link_diagnostic_valid &&
        context->link_diagnostic_generation == generation &&
        context->link_diagnostic_status == status &&
        context->link_diagnostic_revision_before == revision &&
        context->link_diagnostic_revision_after == revision_after &&
        context->link_diagnostic_events == events &&
        context->link_diagnostic_last_event == last_event &&
        context->link_diagnostic_kind == kind &&
        context->link_diagnostic_reason == reason)
        return;

    bug("[WiFiLink] g=%u st=%ld rb=%u ra=%u ev=%u lastid=%u k=%u reason=%u\n",
        (unsigned)generation, (long)status, (unsigned)revision,
        (unsigned)revision_after, (unsigned)events, (unsigned)last_event,
        (unsigned)kind, (unsigned)reason);
    context->link_diagnostic_valid = TRUE;
    context->link_diagnostic_generation = generation;
    context->link_diagnostic_status = status;
    context->link_diagnostic_revision_before = revision;
    context->link_diagnostic_revision_after = revision_after;
    context->link_diagnostic_events = events;
    context->link_diagnostic_last_event = last_event;
    context->link_diagnostic_kind = kind;
    context->link_diagnostic_reason = reason;
}
#endif

/* Query a new event revision immediately; when association is enabled, also
 * refresh at most once per second to detect loss without an event hint.
 * The query runs outside client/controller locks, on the serialized owner.
 * A hint is not an attempt ID. Native service compares a correlated snapshot
 * against its still-committed target before reopening traffic.
 * Events drained during exchange invalidate the captured revision, including
 * a same-AP reconnect; later events invalidate the stored snapshot in callback.
 * A late/failed query cannot retain a previous matching snapshot. */
static int wifi_owner_query_link_snapshot(struct wifi_probe_context *context,
    struct p4_hosted_owner *owner, struct wifi_owner_control *control,
    struct p4_hosted_fifo *fifo, unsigned checksum)
{
    /* At the bootstrap bus rate, draining queued data and allowing the SD
     * slot its turns can take longer than the interval between checks. */
    const ULONG timeout_us = WIFI_AP_QUERY_TIMEOUT_US;
    ULONG generation = context->generation;
    ULONG revision = context->link_observation.revision;
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    ULONG events_before;
#endif
    ULONG started, wait;
    unsigned index;
    struct P4WifiBase *base = wifi_resource_base;
    context->link_query_revision = revision;
    context->link_snapshot_matches_hint = FALSE;
    p4host_zero(&context->link_snapshot, sizeof(context->link_snapshot));
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    started = wifi_owner_now(context);
    context->link_query_started = started;
    ObtainSemaphore(&base->client_lock);
    if (base->link_state != P4_WIFI_LINK_CHECKING) {
        base->associated = FALSE;
        base->link_state = P4_WIFI_LINK_UNKNOWN;
        p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
    }
    ReleaseSemaphore(&base->client_lock);
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    events_before = context->owner_events;
#endif
    if (!wifi_owner_request(context, owner, control, fifo, checksum, 294u,
                            timeout_us)) {
        p4host_zero(&control->ap_info, sizeof(control->ap_info));
        return 0;
    }
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    /* Numeric metadata only, after the UID-correlated response decoder.
     * This is an observation, not permission to publish a stale snapshot.
     * Record changed revisions before the existing rejection below. */
    wifi_owner_log_link_snapshot(context, control, generation, revision,
                                 events_before);
#endif
    if (context->generation != generation ||
        context->link_observation.generation != generation ||
        context->link_observation.revision != revision ||
        context->link_query_revision != revision) {
        p4host_zero(&control->ap_info, sizeof(control->ap_info));
        return 1;
    }
    /* Exchange checks transport deadlines; include decode/callback time. */
    if (!wifi_owner_remaining(context, started, timeout_us)) {
        p4host_zero(&control->ap_info, sizeof(control->ap_info));
        p4_hosted_owner_cancel(owner, fifo, generation);
        return 0;
    }
    wait = wifi_owner_remaining(context, started, timeout_us);
    if (wait > P4_HOSTED_OWNER_MAX_ACQUIRE_US) wait = P4_HOSTED_OWNER_MAX_ACQUIRE_US;
    if (!wait || !wifi_owner_acquire(context, wait)) {
        p4host_zero(&control->ap_info, sizeof(control->ap_info));
        p4_hosted_owner_cancel(owner, fifo, generation);
        return 0;
    }
    index = wifi_tx_session(context, generation) && !owner->poisoned &&
        !fifo->poisoned && wifi_owner_remaining(context, started, timeout_us);
    wifi_owner_release(context);
    if (!index) {
        p4host_zero(&control->ap_info, sizeof(control->ap_info));
        p4_hosted_owner_cancel(owner, fifo, generation);
        return 0;
    }
    CopyMem(&control->ap_info, &context->link_snapshot,
            sizeof(context->link_snapshot));
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    if (context->link_snapshot.status == 0) {
        unsigned nonzero = 0;
        const struct p4_hosted_scan_record *ap = &context->link_snapshot.ap;
        /* A station transition or disconnect invalidates the prior hint.
         * An AP-only snapshot cannot reopen that link; wait for a connected
         * observation without granting completion or extending its deadline.
         * The snapshot can precede the callback; this is not a transport fault. */
        if (context->link_observation.kind == P4_HOSTED_LINK_DOWN ||
            context->link_observation.kind == P4_HOSTED_LINK_STATION_START ||
            context->link_observation.kind == P4_HOSTED_LINK_STATION_STOP) {
            return 1;
        }
        if (context->accepted_profile) {
            BOOL matches = context->accepted_generation == generation &&
                context->link_observation.generation == generation &&
                context->accepted_revision != 0 &&
                context->accepted_revision == revision &&
                ((context->accepted_profile == P4_WIFI_FULLMAC_OPEN &&
                    context->accepted_ap.authmode == 0) ||
                 (context->accepted_profile == P4_WIFI_FULLMAC_WPA2_CCMP &&
                    context->accepted_ap.authmode == 3) ||
                 (context->accepted_profile == P4_WIFI_FULLMAC_SAE_CCMP_PMF &&
                    context->accepted_ap.authmode == 6)) &&
                context->link_observation.kind == P4_HOSTED_LINK_UP_HINT &&
                !context->link_observation.status &&
                context->link_observation.authmode ==
                    (LONG)context->accepted_ap.authmode &&
                ap->ssid_size == context->accepted_ap.ssid_length &&
                ap->primary == context->accepted_ap.channel &&
                ap->pairwise_cipher == (context->accepted_ap.authmode ? 4 : 0) &&
                ap->group_cipher == (context->accepted_ap.authmode ? 4 : 0) &&
                (context->accepted_profile == P4_WIFI_FULLMAC_SAE_CCMP_PMF ?
                    (ap->authmode == 6 || ap->authmode == 7) :
                    ap->authmode == (LONG)context->accepted_ap.authmode);
            if (!ap->ssid_size || ap->ssid_size > 32) matches = FALSE;
            for (index = 0; matches && index < ap->ssid_size; ++index)
                if (ap->ssid[index] != context->accepted_ap.ssid[index] ||
                    ap->ssid[index] != context->link_observation.ssid[index])
                    matches = FALSE;
            if (context->link_observation.ssid_length != ap->ssid_size ||
                context->link_observation.channel != ap->primary)
                matches = FALSE;
            for (index = 0; matches && index < 6; ++index)
                if (ap->bssid[index] != context->accepted_ap.bssid[index] ||
                    ap->bssid[index] != context->link_observation.bssid[index])
                    matches = FALSE;
            /* A contradictory authenticated identity cannot be adopted as a
             * new link. Retire the owner through its existing failure path. */
            if (!matches) {
                p4_hosted_owner_cancel(owner, fifo, generation);
                return 0;
            }
        }
        for (index = 0; index < 6; ++index) nonzero |= ap->bssid[index];
        if (!nonzero || (ap->bssid[0] & 1u) || !ap->ssid_size ||
            ap->ssid_size > 32 || !ap->primary || ap->primary > 14 ||
            (!context->accepted_profile && ap->authmode != 0 && ap->authmode != 3 &&
             ap->authmode != P4_WIFI_AUTH_WPA2_WPA3_PSK) ||
            ap->pairwise_cipher != (ap->authmode ? 4 : 0) ||
            ap->group_cipher != (ap->authmode ? 4 : 0)) {
#if P4_WIFI_ASSOC_DIAGNOSTICS
            bug("[WiFiLink] AP snapshot refused profile=%u auth=%ld obs_auth=%ld "
                "pair=%ld group=%ld chan=%lu\n",
                (unsigned)context->accepted_profile, (LONG)ap->authmode,
                (LONG)context->link_observation.authmode,
                (LONG)ap->pairwise_cipher, (LONG)ap->group_cipher,
                (ULONG)ap->primary);
#endif
            p4_hosted_owner_cancel(owner, fifo, generation);
            return 0;
        }
    } else if (context->link_snapshot.status != 0x300f) {
        p4_hosted_owner_cancel(owner, fifo, generation);
        return 0;
    }
    ObtainSemaphore(&base->client_lock);
    if (context->link_snapshot.status == 0x300f) {
        base->associated = FALSE;
        p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
        base->link_state = P4_WIFI_LINK_DOWN;
    } else if (context->link_snapshot.status == 0 &&
               context->link_snapshot.ap.ssid_size > 0 &&
               context->link_snapshot.ap.ssid_size <= 32) {
        CopyMem(context->link_snapshot.ap.ssid, base->observed_ap.ssid,
                context->link_snapshot.ap.ssid_size);
        base->observed_ap.ssid_length = context->link_snapshot.ap.ssid_size;
        CopyMem(context->link_snapshot.ap.bssid, base->observed_ap.bssid, 6);
        base->observed_ap.channel = context->link_snapshot.ap.primary;
        base->observed_ap.authmode = context->accepted_profile ?
            context->accepted_ap.authmode : (ULONG)context->link_snapshot.ap.authmode;
        base->link_state = P4_WIFI_LINK_UP;
    }
    ReleaseSemaphore(&base->client_lock);
    if (context->link_snapshot.status != 0 ||
        context->link_snapshot.ap.ssid_size != context->link_observation.ssid_length ||
        context->link_snapshot.ap.ssid_size > P4_HOSTED_ASSOCIATION_SSID_SIZE ||
        context->link_snapshot.ap.primary != context->link_observation.channel ||
        (context->accepted_profile ?
            context->accepted_ap.authmode !=
                (ULONG)context->link_observation.authmode :
            !p4_wifi_bss_link_auth_consistent(
                context->link_snapshot.ap.authmode,
                context->link_observation.authmode)))
        return 1;
    for (index = 0; index < context->link_snapshot.ap.ssid_size; ++index)
        if (context->link_snapshot.ap.ssid[index] != context->link_observation.ssid[index])
            return 1;
    for (index = 0; index < P4_HOSTED_ASSOCIATION_BSSID_SIZE; ++index)
        if (context->link_snapshot.ap.bssid[index] != context->link_observation.bssid[index])
            return 1;
    context->link_snapshot_matches_hint = TRUE;
    return 1;
}

/* Called with client_lock held, so client registration cannot change.
 * Only the owner service can commit a new device selection. A selection
 * invalidated concurrently stays uncommitted throughout replay, and the
 * device's frame callback checks its selection token before completion. */
static int wifi_owner_refresh_link_snapshot(struct wifi_probe_context *context,
    struct p4_hosted_owner *owner, struct wifi_owner_control *control,
    struct p4_hosted_fifo *fifo, unsigned checksum)
{
    const ULONG refresh_interval_us = 1000000UL;
    struct P4WifiBase *base = wifi_resource_base;
    struct wifi_refresh_frames *held = &control->refresh_frames;
    struct p4_wifi_link_info previous = base->observed_ap;
    ULONG generation = context->generation;
    ULONG revision = context->link_observation.revision;
    BOOL periodic = context->link_query_revision == revision;
    BOOL checking, verified;
    unsigned index;
    int ok;

    if (periodic && (!base->association_enabled ||
        (ULONG)(wifi_owner_now(context) - context->link_query_started) < refresh_interval_us))
        return 1;

    if (periodic && base->ready && base->associated && base->client &&
        base->link_state == P4_WIFI_LINK_UP && revision &&
        context->link_observation.generation == generation &&
        context->link_observation.kind == P4_HOSTED_LINK_UP_HINT) {
        context->refresh_frames = held;
        /* Both association APIs can use an AP snapshot already correlated
         * with this link revision. Typed profiles also pin the accepted AP
         * and its negotiated security to that revision. */
        if (P4_WIFI_SDIO_DATA_CLOCK_HZ && context->link_snapshot_matches_hint &&
            (!context->accepted_profile ||
             (context->accepted_generation == generation &&
              context->accepted_revision == revision)))
            base->link_state = P4_WIFI_LINK_CHECKING;
    }

    checking = base->link_state == P4_WIFI_LINK_CHECKING;
    ok = wifi_owner_query_link_snapshot(context, owner, control, fifo, checksum);
    verified = ok && context->refresh_frames == held &&
        context->link_snapshot_matches_hint &&
        context->link_observation.revision == revision &&
        context->host->generation == generation &&
        base->link_state == P4_WIFI_LINK_UP &&
        p4_wifi_link_info_equal(&previous, &base->observed_ap) &&
        !wifi_owner_stopping(context);
    context->refresh_frames = NULL;
    if (checking && !verified) base->associated = FALSE;
    if (base->link_state == P4_WIFI_LINK_CHECKING) {
        base->link_state = P4_WIFI_LINK_UNKNOWN;
        p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
    }

    /* The matched response and any link event in its batch win over data.
     * Never keep frames from that batch for a later refresh. */
    for (index = 0; index < held->count; ++index) {
        struct p4_hosted_owned_frame *frame = &held->items[index];
        if (verified && ok &&
            !base->callbacks->frame(base->client, frame->bytes, frame->size)) {
            p4_hosted_owner_cancel(owner, fifo, generation);
            ok = 0;
        }
        p4host_zero(frame, sizeof(*frame));
    }
#if P4_WIFI_ASSOC_DIAGNOSTICS
    if (held->count || held->overflow || held->checked_rx || held->checked_tx)
        bug("[WiFiRefresh] held=%u verified=%u overflow=%u rx=%u tx=%u\n",
            held->count, (unsigned)verified, held->overflow,
            held->checked_rx, held->checked_tx);
    held->overflow = 0;
    held->checked_rx = 0;
    held->checked_tx = 0;
#endif
    held->count = 0;
    return ok;
}

static BOOL wifi_scan_output_valid(struct P4WifiBase *base,
    struct wifi_device_runtime *runtime, struct p4_wifi_scan_result *output)
{
    const void *objects[] = {base, runtime, runtime->context, runtime->owner,
        runtime->control, runtime->fifo, runtime->context->host, runtime->tx,
        base->callbacks};
    const size_t sizes[] = {sizeof(*base), sizeof(*runtime),
        sizeof(*runtime->context), sizeof(*runtime->owner),
        sizeof(*runtime->control), sizeof(*runtime->fifo),
        sizeof(*runtime->context->host), sizeof(*runtime->tx),
        sizeof(*base->callbacks)};
    uintptr_t start = (uintptr_t)output, end;
    unsigned i;
    if (!output || sizeof(*output) > UINTPTR_MAX - start)
        return FALSE;
    end = start + sizeof(*output);
    for (i = 0; i < sizeof(objects) / sizeof(objects[0]); ++i) {
        uintptr_t first = (uintptr_t)objects[i];
        if (!objects[i])
            continue;
        if (sizes[i] > UINTPTR_MAX - first ||
            (start < first + sizes[i] && first < end))
            return FALSE;
    }
    return TRUE;
}

static BOOL wifi_device_scan(struct P4WifiBase *base,
                             struct p4_wifi_scan_result *output)
{
    struct wifi_device_runtime *runtime;
    struct wifi_owner_control *control;
    ULONG started;
    unsigned scan_stage = 1, visible_records = 0, scan_index;
    BOOL succeeded = FALSE, start_submitted = FALSE;
    if (!base || !base->ready || !base->runtime ||
        (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
         base->maintenance_state != P4_WIFI_MAINT_RELEASED) ||
        base->owner_task != FindTask(NULL))
        return FALSE;
    runtime = base->runtime;
    if (!runtime->context || !runtime->context->host || !runtime->owner ||
        !runtime->control || !runtime->fifo ||
        !runtime->servicing || runtime->scanning || runtime->context->scan_active ||
        runtime->owner->poisoned || runtime->fifo->poisoned ||
        runtime->owner->pending_active || runtime->owner->ids.active_uid ||
        runtime->owner->generation != runtime->context->generation ||
        runtime->fifo->generation != runtime->context->generation ||
        base->client_lock.ss_Owner != FindTask(NULL) ||
        runtime->context->host->lock.ss_Owner == FindTask(NULL) ||
        !wifi_scan_output_valid(base, runtime, output))
        return FALSE;
    control = runtime->control;
    /* No unit semaphore may be held by the service caller. Owner exchange
     * dispatches frame/event callbacks after releasing SDMMC; these callbacks
     * may recursively take client_lock but must not start another operation. */
    runtime->scanning = TRUE;
    runtime->servicing = FALSE;
    p4host_zero(&control->scan_count, sizeof(control->scan_count));
    p4host_zero(&control->scan_result, sizeof(control->scan_result));
    control->scan_capacity = 0;
    started = wifi_owner_now(runtime->context);
    runtime->context->scan_started = started;
    runtime->context->scan_active = TRUE;
    p4host_zero(&control->result, sizeof(control->result));
    if (!wifi_owner_request(runtime->context, runtime->owner, control,
            runtime->fifo, runtime->checksum, 286u,
            wifi_owner_remaining(runtime->context, started, 8000000UL))) {
        start_submitted = control->result.submitted != 0;
        goto finish;
    }
    start_submitted = control->result.submitted != 0;
    scan_stage = 2;
    if (!wifi_owner_request(runtime->context, runtime->owner, control,
            runtime->fifo, runtime->checksum, 288u,
            wifi_owner_remaining(runtime->context, started, 8000000UL)))
        goto finish;
    control->scan_result.total_count = control->scan_count.number;
    if (!control->scan_count.number) {
        /* Named N1E workaround: the pinned peer rejects empty GetAPRecords.
         * Skipping it does not fix that peer defect or prove scan completeness. */
        control->scan_result.empty_records_workaround = TRUE;
        succeeded = TRUE;
        goto finish;
    }
    control->scan_capacity = control->scan_count.number < P4_HOSTED_SCAN_MAX_RECORDS
        ? control->scan_count.number : P4_HOSTED_SCAN_MAX_RECORDS;
    control->scan_result.truncated =
        control->scan_count.number > P4_HOSTED_SCAN_MAX_RECORDS;
    scan_stage = 3;
    succeeded = wifi_owner_request(runtime->context, runtime->owner, control,
        runtime->fifo, runtime->checksum, 289u,
        wifi_owner_remaining(runtime->context, started, 8000000UL)) ? TRUE : FALSE;
finish:
    /* Decoding and callbacks are part of the aggregate budget as well.
     * Never publish a late successful reply as an on-time scan result. */
    if (succeeded && !wifi_owner_remaining(runtime->context, started, 8000000UL)) {
        succeeded = FALSE;
        p4_hosted_owner_cancel(runtime->owner, runtime->fifo,
                               runtime->context->generation);
    }
    /* A failure gets no renewed cleanup deadline and never resurrects a
     * consumed/poisoned session. A successful blocking scan needs no Stop. */
    if (!succeeded && start_submitted && !runtime->owner->poisoned &&
        !runtime->fifo->poisoned) {
        ULONG remaining = wifi_owner_remaining(runtime->context, started, 8000000UL);
        if (runtime->owner->pending_active || !remaining ||
            !wifi_owner_request(runtime->context, runtime->owner, control,
                runtime->fifo, runtime->checksum, 287u, remaining))
            p4_hosted_owner_cancel(runtime->owner, runtime->fifo,
                                   runtime->context->generation);
    }
    if (succeeded)
        CopyMem(&control->scan_result, output, sizeof(*output));
    /* Count-only diagnosis: never print peer records, SSIDs or credentials.
     * One short record fits the lossy 64-byte runtime console endpoint.
     * No wait or renewed transport budget is introduced. */
    for (scan_index = 0;
         scan_index < control->scan_result.aps.record_count &&
         scan_index < P4_HOSTED_SCAN_MAX_RECORDS; ++scan_index)
        if (control->scan_result.aps.records[scan_index].ssid_size)
            ++visible_records;
    bug("[WiFi] scan s=%u ok=%u n=%u r=%u h=%u e=%u\n",
        scan_stage, (unsigned)succeeded, (unsigned)control->scan_count.number,
        (unsigned)control->scan_result.aps.record_count, visible_records,
        (unsigned)control->scan_result.empty_records_workaround);
    p4host_zero(&control->scan_count, sizeof(control->scan_count));
    p4host_zero(&control->scan_result, sizeof(control->scan_result));
    control->scan_capacity = 0;
    runtime->context->scan_active = FALSE;
    runtime->context->scan_started = 0;
    runtime->scanning = FALSE;
    runtime->servicing = TRUE;
    return succeeded;
}

/* Only explicitly supported security profiles may reach credential encoding.
 * Validation occurs before changing link state or issuing any RPC. */
static BOOL wifi_association_target_valid(
    const struct p4_wifi_association_target *target)
{
    ULONG i;
    UBYTE nonzero = 0;
    if (!target || !target->ssid_length || target->ssid_length > 32 ||
        target->channel > 14 ||
        (target->bssid_set != FALSE && target->bssid_set != TRUE) ||
        target->diagnostic_risk_accepted > 1u)
        return FALSE;
    if (!target->fullmac_profile) {
        if ((target->authmode != 0 && target->authmode != 3) ||
            target->pmf_required || target->sae_pwe_h2e ||
            target->diagnostic_risk_accepted) return FALSE;
    } else if (target->fullmac_profile == P4_WIFI_FULLMAC_OPEN) {
        if (target->authmode || target->pmf_required || target->sae_pwe_h2e)
            return FALSE;
    } else if (target->fullmac_profile == P4_WIFI_FULLMAC_WPA2_CCMP) {
        if (target->authmode != 3u || target->pmf_required ||
            target->sae_pwe_h2e) return FALSE;
    } else if (target->fullmac_profile == P4_WIFI_FULLMAC_SAE_CCMP_PMF) {
        if (target->authmode != 6u || target->pmf_required != 1u ||
            target->sae_pwe_h2e < 1u || target->sae_pwe_h2e > 3u)
            return FALSE;
    } else return FALSE;
    if (target->bssid_set) {
        for (i = 0; i < 6; ++i) nonzero |= target->bssid[i];
        if (!nonzero || (target->bssid[0] & 1)) return FALSE;
    }
    if (!target->authmode) return target->password_length == 0;
    if (target->fullmac_profile == P4_WIFI_FULLMAC_SAE_CCMP_PMF) {
        if (!target->password_length || target->password_length > 63u)
            return FALSE;
        for (i = 0; i < target->password_length; ++i)
            if (!target->password[i]) return FALSE;
        return TRUE;
    }
    if (target->password_length < 8 || target->password_length > 64)
        return FALSE;
    for (i = 0; i < target->password_length; ++i) {
        UBYTE c = target->password[i];
        if (target->password_length == 64) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                  (c >= 'A' && c <= 'F'))) return FALSE;
        } else if (c < 32 || c > 126) return FALSE;
    }
    return TRUE;
}

/* Marks a control status that no reply has decoded. ESP error codes are
 * small positive values, so this never collides with a peer status. */
#define WIFI_STATUS_UNDECODED ((int32_t)0x7fffffff)
/* Mains-powered boards trade C6 power for latency and throughput. */
#ifndef P4_WIFI_PS_NONE
#define P4_WIFI_PS_NONE 1
#endif
static BOOL wifi_storage_refusal_reported, wifi_ps_refusal_reported;

static BOOL wifi_association_ap_matches(
    const struct p4_wifi_association_target *target,
    const struct p4_hosted_sta_ap_info *ap)
{
    ULONG i;
    UBYTE nonzero = 0;
    for (i = 0; i < 6; ++i) nonzero |= ap->ap.bssid[i];
    if (!nonzero || (ap->ap.bssid[0] & 1) ||
        !ap->ap.primary || ap->ap.primary > 14 ||
        ap->status || ap->ap.ssid_size != target->ssid_length ||
        (target->channel && ap->ap.primary != target->channel) ||
        (target->fullmac_profile == P4_WIFI_FULLMAC_SAE_CCMP_PMF ?
            (ap->ap.authmode != 6 && ap->ap.authmode != 7) :
         target->fullmac_profile ?
            ap->ap.authmode != (LONG)target->authmode :
            !p4_wifi_legacy_bss_auth_ok(target->authmode, ap->ap.authmode)) ||
        ap->ap.pairwise_cipher != (target->authmode ? 4 : 0) ||
        ap->ap.group_cipher != (target->authmode ? 4 : 0)) return FALSE;
    for (i = 0; i < target->ssid_length; ++i)
        if (ap->ap.ssid[i] != target->ssid[i]) return FALSE;
    if (target->bssid_set)
        for (i = 0; i < 6; ++i)
            if (ap->ap.bssid[i] != target->bssid[i]) return FALSE;
    return TRUE;
}

/* IDF STA_CONNECTED is emitted after its handshake and reports connection
 * authmode. AP-info reports BSS mode: a transition BSS may be 7 while a SAE
 * connection is 6. UID0 has no attempt ID; this local baseline rejects events
 * already observed before CONNECT, not arbitrarily delayed peer events.
 * Admission still requires serialized teardown/configuration and a stable
 * correlated current-AP snapshot. Never publish a bare event as link-up. */
static BOOL wifi_association_event_matches(
    const struct p4_wifi_association_target *target,
    const struct p4_hosted_sta_ap_info *ap,
    const struct p4_hosted_link_observation *event,
    ULONG generation, ULONG connect_revision)
{
    ULONG i;
    if (!target || !ap || !event ||
        (!target->fullmac_profile && target->authmode != 3u) ||
        !generation || event->generation != generation ||
        event->revision <= connect_revision ||
        event->kind != P4_HOSTED_LINK_UP_HINT || event->status ||
        (target->fullmac_profile ?
            event->authmode != (LONG)target->authmode :
            !p4_wifi_legacy_link_auth_ok(target->authmode, ap->ap.authmode,
                                         event->authmode)) ||
        ap->status ||
        !target->ssid_length || target->ssid_length > 32u ||
        event->ssid_length != target->ssid_length ||
        ap->ap.ssid_size != target->ssid_length ||
        event->channel != ap->ap.primary)
        return FALSE;
    for (i = 0; i < target->ssid_length; ++i)
        if (event->ssid[i] != target->ssid[i] ||
            event->ssid[i] != ap->ap.ssid[i]) return FALSE;
    for (i = 0; i < 6u; ++i)
        if (event->bssid[i] != ap->ap.bssid[i]) return FALSE;
    return TRUE;
}

/* A host generation alone does not prove a reset. The owner captures and
 * consumes its actual reset-pulse record before initial startup. Allow only
 * that startup's START, including its immediately pending late START; any
 * intervening link/lifecycle transition defeats the exact revision match. */
static void wifi_owner_initial_join_start(struct wifi_probe_context *context,
                                          BOOL fresh_reset)
{
    const struct p4_hosted_link_observation *link = &context->link_observation;
    context->first_join_pending = FALSE;
    context->first_join_revision = 0;
    if (fresh_reset != TRUE || context->owner_started != TRUE ||
        !context->generation || link->generation != context->generation ||
        link->status || link->revision == UINT32_MAX)
        return;
    if (link->kind == P4_HOSTED_LINK_STATION_START && link->revision) {
        context->first_join_revision = link->revision;
    } else if ((link->kind == P4_HOSTED_LINK_NONE && !link->revision) ||
               (link->kind == P4_HOSTED_LINK_STATION_STOP && link->revision)) {
        context->first_join_revision = link->revision + 1;
    } else {
        return;
    }
    context->first_join_pending = TRUE;
}

static BOOL wifi_device_associate(struct P4WifiBase *base,
    const struct p4_wifi_association_target *target,
    const struct p4_wifi_association_cancel *cancel)
{
    struct wifi_device_runtime *runtime;
    struct wifi_probe_context *context;
    struct wifi_owner_control *control;
    struct p4_wifi_association_target owned;
    struct p4_wifi_association_cancel hooks;
    ULONG started, generation, remaining, wait, revision, connect_revision;
    unsigned polls, association_stage = 1, association_rpc = 0;
    BOOL succeeded = FALSE, mutated = FALSE;
    BOOL initial_candidate, first_idle_join = FALSE;
    BOOL attempt_down_observed = FALSE;
    BOOL wpa2, reuse_config = FALSE;
    ULONG disconnect_revision = 0;
    BOOL disconnect_event_required = FALSE;
    BOOL connect_retried = FALSE;
    if (!base || !base->ready || !base->association_enabled || !base->runtime ||
        (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
         base->maintenance_state != P4_WIFI_MAINT_RELEASED) ||
        base->owner_task != FindTask(NULL) || !cancel || !cancel->cancelled ||
        !wifi_association_target_valid(target)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        bug("[WiFiJoin] s=0 r=0 st=-1 ok=0\n");
#endif
        return FALSE;
    }
#if !(P4_WIFI_C6_ASSOCIATION_RELEASED && P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED)
    /* The build-level diagnostic exception is not implicit per-attempt
     * permission for a SAE attempt. Keep that distinction at the owner too. */
    if (target->fullmac_profile && !target->diagnostic_risk_accepted)
        return FALSE;
#endif
    runtime = base->runtime;
    context = runtime->context;
    if (!context || !context->host || !runtime->owner || !runtime->fifo ||
        !runtime->control || !runtime->servicing || runtime->scanning ||
        context->scan_active || context->association_active ||
        runtime->owner->poisoned || runtime->fifo->poisoned ||
        runtime->owner->pending_active || runtime->owner->ids.active_uid ||
        runtime->owner->generation != context->generation ||
        runtime->fifo->generation != context->generation ||
        base->client_lock.ss_Owner != FindTask(NULL) ||
        context->host->lock.ss_Owner == FindTask(NULL) ||
        cancel->cancelled(cancel->context)) {
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
        bug("[WiFiJoin] s=1 r=0 st=-1 ok=0\n");
#endif
        return FALSE;
    }
    /* An admitted attempt consumes this history even when it later fails or
     * is cancelled. No retry, explicit leave or maintenance may re-arm it. */
    initial_candidate = context->first_join_pending;
    context->first_join_pending = FALSE;
    CopyMem(target, &owned, sizeof(owned));
    wpa2 = owned.authmode == 3u;
    CopyMem(cancel, &hooks, sizeof(hooks));
    control = runtime->control;
    generation = context->generation;
    started = wifi_owner_now(context);
    context->association_started = started;
    context->association_cancel = &hooks;
    context->association_active = TRUE;
    context->association_ap_query_stale = FALSE;
    runtime->scanning = TRUE; /* Serialize all transport service operations. */
    runtime->servicing = FALSE;
    base->associated = FALSE;
    base->link_state = P4_WIFI_LINK_UNKNOWN;
    context->accepted_profile = 0;
    context->accepted_generation = 0;
    context->accepted_revision = 0;
    p4host_zero(&context->accepted_ap, sizeof(context->accepted_ap));
    p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
    p4host_zero(&control->sta_config, sizeof(control->sta_config));
    p4host_zero(&base->confirmed_ap, sizeof(base->confirmed_ap));
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    control->status = -1;
    if (initial_candidate == TRUE && control->startup_ok == 1 &&
        context->owner_started == TRUE &&
        context->link_observation.generation == generation &&
        context->link_observation.status == 0 &&
        ((context->link_observation.kind == P4_HOSTED_LINK_STATION_START &&
          context->link_observation.revision == context->first_join_revision) ||
         ((context->link_observation.kind == P4_HOSTED_LINK_NONE ||
           context->link_observation.kind == P4_HOSTED_LINK_STATION_STOP) &&
          context->link_observation.revision + 1 == context->first_join_revision))) {
        unsigned absent_samples = 0;
        /* The reference begins an idle first join with CONFIG/CONNECT.
         * Two fresh UID-correlated absent snapshots must agree with this
         * one-shot startup revision. This does not bypass typed admission,
         * negotiated security checks or the original operation deadline. */
        association_stage = 2;
        association_rpc = 294;
        for (polls = 0; polls < 500; ++polls) {
            if (wifi_assoc_remaining(context, started) <
                P4_WIFI_ASSOC_CLEANUP_RESERVE_US) goto finish;
            revision = context->link_observation.revision;
            context->association_ap_query_stale = FALSE;
            if (!wifi_owner_request(context, runtime->owner, control,
                    runtime->fifo, runtime->checksum, 294u,
                    wifi_assoc_remaining(context, started)))
                goto finish;
            if (wifi_owner_stopping(context)) goto finish;
            if (context->association_ap_query_stale) {
                absent_samples = 0;
                wifi_yield(context);
                continue;
            }
            if (control->ap_info.status == 0) break;
            if (control->ap_info.status != 0x300f) goto finish;
            if (context->link_observation.generation != generation ||
                context->link_observation.status != 0)
                break;
            if (context->link_observation.kind == P4_HOSTED_LINK_STATION_START &&
                context->link_observation.revision == context->first_join_revision) {
                if (revision == context->link_observation.revision)
                    ++absent_samples;
                else
                    absent_samples = 0;
                if (absent_samples == 2) {
                    first_idle_join = TRUE;
                    goto configure;
                }
            } else if ((context->link_observation.kind == P4_HOSTED_LINK_NONE ||
                        context->link_observation.kind == P4_HOSTED_LINK_STATION_STOP) &&
                       context->link_observation.revision == revision &&
                       revision + 1 == context->first_join_revision) {
                absent_samples = 0;
            } else {
                break;
            }
            wifi_yield(context);
        }
        if (polls == 500) goto finish;
        /* Contradictory decoded state loses the optimization, not the
         * teardown requirement. Failed/ambiguous queries return above. */
    }
disconnect:
    mutated = TRUE; /* Even an ambiguous Disconnect must not retain link-up. */
    association_stage = 2;
    association_rpc = 283;
    disconnect_revision = context->link_observation.revision;
    if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
            runtime->checksum, 283u,
            wifi_assoc_remaining(context, started)) &&
        (control->status != 0x300f || runtime->owner->poisoned ||
         runtime->fifo->poisoned)) goto finish;
    if (wifi_owner_stopping(context)) goto finish;
    /* ACK reports API acceptance, not completion of the asynchronous leave.
     * An idle peer acknowledges with 0 (or NOT_CONNECT) and posts no event,
     * so the leave's DOWN is required only while a CONNECT of ours may be
     * active. This orders events only, never grants association. */
    if (!control->association_reply_valid ||
        (control->status != 0 && control->status != 0x300f)) goto finish;
    disconnect_event_required = control->status == 0 &&
                                context->peer_connect_outstanding;
    association_stage = 3;
    association_rpc = 294;
    for (polls = 0; polls < 500 && !wifi_owner_stopping(context); ++polls) {
        if (wifi_assoc_remaining(context, started) <
            P4_WIFI_ASSOC_CLEANUP_RESERVE_US) goto finish;
        revision = context->link_observation.revision;
        context->association_ap_query_stale = FALSE;
        if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
                runtime->checksum, 294u,
                wifi_assoc_remaining(context, started))) goto finish;
        if (wifi_owner_stopping(context)) goto finish;
        if (context->link_observation.revision != revision ||
            context->association_ap_query_stale) {
            wifi_yield(context);
            continue;
        }
        if (control->ap_info.status == 0x300f) {
            if (!p4_wifi_leave_observed(disconnect_event_required,
                    &context->link_observation, generation,
                    disconnect_revision)) {
                /* Absence alone does not drain a queued leave event. Query
                 * while dispatching events, within the original deadline;
                 * no CONFIG or CONNECT may overtake this observed leave. */
                wifi_yield(context);
                continue;
            }
            break;
        }
        /* Disconnect ACK may precede actual link loss, just as on the
         * explicit teardown path. Wait for correlated absence within the
         * original deadline; no CONFIG/CONNECT or traffic before that. */
        if (control->ap_info.status != 0) goto finish;
        wifi_yield(context);
    }
    if (polls == 500 || wifi_owner_stopping(context)) goto finish;
    /* ESP_ERR_WIFI_NOT_CONNECT is required, not inferred from any error. */
    if (reuse_config) goto connect;
configure:
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    bug("[WiFiPrelude] first=%u g=%u rev=%u\n",
        (unsigned)first_idle_join, (unsigned)generation,
        (unsigned)context->link_observation.revision);
#endif
    (void)first_idle_join;
    /* Ask the C6 to keep the station configuration in RAM before it receives
     * credentials. Peer firmware is outside AROS; a decoded refusal is
     * reported once and does not block association. Transport loss does. */
    association_rpc = 313;
    control->status = WIFI_STATUS_UNDECODED;
    if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
            runtime->checksum, 313u,
            wifi_assoc_remaining(context, started))) {
        if (control->status == WIFI_STATUS_UNDECODED ||
            runtime->owner->poisoned || runtime->fifo->poisoned) goto finish;
        if (!wifi_storage_refusal_reported) {
            wifi_storage_refusal_reported = TRUE;
            bug("[WiFi] C6 refused RAM-only configuration storage (status %ld)\n",
                (long)control->status);
        }
    }
    if (wifi_owner_stopping(context)) goto finish;
#if P4_WIFI_PS_NONE
    /* Modem sleep makes the AP buffer frames until the next beacon wake-up.
     * Same refusal policy as the storage request above. */
    association_rpc = 270;
    control->status = WIFI_STATUS_UNDECODED;
    if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
            runtime->checksum, 270u,
            wifi_assoc_remaining(context, started))) {
        if (control->status == WIFI_STATUS_UNDECODED ||
            runtime->owner->poisoned || runtime->fifo->poisoned) goto finish;
        if (!wifi_ps_refusal_reported) {
            wifi_ps_refusal_reported = TRUE;
            bug("[WiFi] C6 refused power-save off (status %ld)\n",
                (long)control->status);
        }
    }
    if (wifi_owner_stopping(context)) goto finish;
#endif
    control->sta_config.ssid = owned.ssid;
    control->sta_config.ssid_length = owned.ssid_length;
    control->sta_config.password = owned.password;
    control->sta_config.password_length = owned.password_length;
    control->sta_config.bssid_set = owned.bssid_set;
    control->sta_config.bssid = owned.bssid_set ? owned.bssid : NULL;
    control->sta_config.bssid_length = owned.bssid_set ? 6 : 0;
    control->sta_config.channel = owned.channel;
    control->sta_config.threshold_rssi = -127;
    control->sta_config.threshold_authmode = owned.authmode;
    control->sta_config.pmf_capable = owned.pmf_required;
    control->sta_config.pmf_required = owned.pmf_required;
    control->sta_config.sae_pwe_h2e = owned.sae_pwe_h2e;
    association_stage = 4;
    association_rpc = 284;
    mutated = TRUE; /* CONFIG may have side effects even without a reply. */
    if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
            runtime->checksum, 284u,
            wifi_assoc_remaining(context, started))) goto finish;
    p4host_zero(owned.password, sizeof(owned.password));
    p4host_zero(&control->sta_config, sizeof(control->sta_config));
    /* The selected CONFIG exchange may have drained after supersession or
     * Close. Do not submit CONNECT for that abandoned caller. Cleanup below
     * ignores its publication hook, but keeps the original deadline. */
connect:
    if (wifi_owner_stopping(context)) goto finish;
    connect_revision = context->link_observation.revision;
    association_stage = 5;
    association_rpc = 282;
    /* Set before sending: a lost reply leaves the peer state unknown. */
    context->peer_connect_outstanding = TRUE;
    if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
            runtime->checksum, 282u,
            wifi_assoc_remaining(context, started))) goto finish;
    association_stage = 6;
    association_rpc = 294;
    for (polls = 0; polls < 500 && !wifi_owner_stopping(context); ++polls) {
        if (wifi_assoc_remaining(context, started) <
            P4_WIFI_ASSOC_CLEANUP_RESERVE_US) goto finish;
        association_stage = 6;
        revision = context->link_observation.revision;
        context->association_ap_query_stale = FALSE;
        if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
                runtime->checksum, 294u,
                wifi_assoc_remaining(context, started))) goto finish;
        if (wifi_owner_stopping(context)) goto finish;
        /* An event drained after this reply can already supersede it. Never
         * reopen traffic with that stale snapshot; query again without giving
         * the operation a fresh deadline. */
        if (context->link_observation.revision != revision ||
            context->association_ap_query_stale) {
            wifi_yield(context);
            continue;
        }
        if (!control->ap_info.status) {
            association_stage = 7;
            /* The C6 can report an incomplete AP record (no SSID yet) during
             * the WPA2 or SAE handshake. Every attempt that requires its
             * connected event validates a fresh snapshot after it. */
            if ((wpa2 || owned.fullmac_profile) &&
                revision == connect_revision) {
                wifi_yield(context);
                continue;
            }
#if P4_WIFI_ASSOC_DIAGNOSTICS
            bug("[WiFiMatch] target=%lu profile=%u ap_auth=%ld pair=%ld group=%ld "
                "chan=%ld ev_kind=%ld ev_auth=%ld ap_ok=%u\n",
                (ULONG)owned.authmode, (unsigned)owned.fullmac_profile,
                (LONG)control->ap_info.ap.authmode,
                (LONG)control->ap_info.ap.pairwise_cipher,
                (LONG)control->ap_info.ap.group_cipher,
                (LONG)control->ap_info.ap.primary,
                (LONG)context->link_observation.kind,
                (LONG)context->link_observation.authmode,
                (unsigned)wifi_association_ap_matches(&owned, &control->ap_info));
#endif
            if (!wifi_association_ap_matches(&owned, &control->ap_info) ||
                wifi_owner_stopping(context)) goto finish;
            if ((wpa2 || owned.fullmac_profile) &&
                !wifi_association_event_matches(&owned, &control->ap_info,
                    &context->link_observation, generation, connect_revision)) {
                /* A snapshot can precede its connected event. Keep waiting
                 * within the original deadline, never grant snapshot-only
                 * completion. A fresh contradictory event fails closed. */
                if (context->link_observation.generation != generation ||
                    context->link_observation.revision > connect_revision)
                    goto finish;
                wifi_yield(context);
                continue;
            }
            remaining = wifi_assoc_remaining(context, started);
            association_stage = 8;
            wait = remaining < P4_HOSTED_OWNER_MAX_ACQUIRE_US ? remaining :
                P4_HOSTED_OWNER_MAX_ACQUIRE_US;
            if (!wait || !wifi_owner_acquire(context, wait)) goto finish;
            succeeded = wifi_tx_session(context, generation) &&
                !runtime->owner->poisoned && !runtime->fifo->poisoned &&
                context->link_observation.generation == generation &&
                context->link_observation.revision == revision &&
                !context->association_ap_query_stale &&
                ((!wpa2 && !owned.fullmac_profile) ||
                    wifi_association_event_matches(&owned, &control->ap_info,
                        &context->link_observation, generation, connect_revision)) &&
                wifi_assoc_remaining(context, started);
            wifi_owner_release(context);
            /* Cancellation hooks never execute with controller ownership. */
            if (wifi_owner_stopping(context)) succeeded = FALSE;
            if (succeeded) {
                CopyMem(control->ap_info.ap.ssid, base->confirmed_ap.ssid,
                        control->ap_info.ap.ssid_size);
                base->confirmed_ap.ssid_length = control->ap_info.ap.ssid_size;
                CopyMem(control->ap_info.ap.bssid, base->confirmed_ap.bssid, 6);
                base->confirmed_ap.channel = control->ap_info.ap.primary;
                base->confirmed_ap.authmode = owned.fullmac_profile ?
                    owned.authmode : (ULONG)control->ap_info.ap.authmode;
                CopyMem(&base->confirmed_ap, &base->observed_ap,
                        sizeof(base->observed_ap));
                if (owned.fullmac_profile) {
                    CopyMem(&base->confirmed_ap, &context->accepted_ap,
                            sizeof(context->accepted_ap));
                    context->accepted_generation = generation;
                    context->accepted_revision = revision;
                    context->accepted_profile = owned.fullmac_profile;
                }
                base->link_state = P4_WIFI_LINK_UP;
            }
            /* A radio snapshot is not the device's current selection commit.
             * Keep traffic closed until the serialized service caller fences
             * its owned attempt under the unit lock and publishes the link. */
            goto finish;
        }
        if (control->ap_info.status != 0x300f) goto finish;
        /* Every attempt is fenced, so a DOWN observed after this CONNECT
         * belongs to it. With a stable, correlated NOT_CONNECT it ends the
         * attempt instead of polling into the deadline. */
        if (context->link_observation.generation == generation &&
            revision > connect_revision &&
            context->link_observation.kind == P4_HOSTED_LINK_DOWN &&
            context->link_observation.status == 0) {
            /* The installed C6 often drops its first connection after a
             * reset, for WPA2 and SAE alike: the AP completes the handshake,
             * then the C6 leaves without STA_CONNECTED (reasons 8, 2 and 203
             * seen, measured 2026-12-08; cause inside the C6). It retains
             * the configured credentials across the leave: reconnect once
             * without retaining the host key. An immediate retry failed
             * with ASSOC_FAIL, so pause first. */
            if (!connect_retried &&
                wifi_assoc_remaining(context, started) >=
                    P4_WIFI_ASSOC_RETRY_MIN_US &&
                (wpa2 || owned.fullmac_profile ||
                 (!owned.authmode && !owned.password_length))) {
                connect_retried = TRUE;
                first_idle_join = FALSE;
                reuse_config = wpa2 || owned.fullmac_profile;
                Delay(25);
                goto disconnect;
            }
            attempt_down_observed = TRUE;
            association_stage = 9;
            goto finish;
        }
        wifi_yield(context);
    }
finish:
    /* Snapshot the failed exchange before cleanup overwrites its status.
     * Numeric stages only; never emit identities, keys or payload bytes.
     * This opt-in observer does not extend the RPC deadline or admit a link. */
#if defined(P4_WIFI_ASSOC_DIAGNOSTICS) && P4_WIFI_ASSOC_DIAGNOSTICS
    bug("[WiFiJoin] s=%u r=%u st=%ld v=%u ok=%u\n",
        association_stage, association_rpc,
        (LONG)(!control->association_reply_valid ? -1 :
            association_rpc == 294 ? control->ap_info.status : control->status),
        control->association_reply_valid,
        (unsigned)succeeded);
#endif
    (void)association_stage;
    (void)association_rpc;
    /* Publication cancellation is not a transport abort. Once a correlated
     * exchange has drained, clean up within the same remaining budget without
     * allowing its caller's cancel hook to abort the cleanup itself. */
    context->association_cancel = NULL;
    if (!succeeded && mutated && !attempt_down_observed) {
        remaining = wifi_assoc_remaining(context, started);
        if (runtime->owner->poisoned || runtime->fifo->poisoned ||
            wifi_owner_stopping(context) || !remaining ||
            !wifi_owner_request(context, runtime->owner, control, runtime->fifo,
                runtime->checksum, 283u, remaining))
            p4_hosted_owner_cancel(runtime->owner, runtime->fifo, generation);
    }
    p4host_zero(&owned, sizeof(owned));
    p4host_zero(&hooks, sizeof(hooks));
    p4host_zero(&control->sta_config, sizeof(control->sta_config));
    p4host_zero(control->request, sizeof(control->request));
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    context->association_cancel = NULL;
    context->association_active = FALSE;
    context->association_ap_query_stale = FALSE;
    context->association_started = 0;
    runtime->scanning = FALSE;
    runtime->servicing = TRUE;
    return succeeded;
}

static BOOL wifi_device_disconnect(struct P4WifiBase *base)
{
    struct wifi_device_runtime *runtime;
    struct wifi_probe_context *context;
    struct wifi_owner_control *control;
    ULONG started, generation, revision, wait;
    unsigned polls;
    BOOL succeeded = FALSE;
    if (!base || !base->ready || !base->association_enabled || !base->runtime ||
        (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
         base->maintenance_state != P4_WIFI_MAINT_RELEASED) ||
        base->owner_task != FindTask(NULL) ||
        base->client_lock.ss_Owner != FindTask(NULL)) return FALSE;
    runtime = base->runtime;
    context = runtime->context;
    if (!context || !context->host || !runtime->owner || !runtime->fifo ||
        !runtime->control || !runtime->servicing || runtime->scanning ||
        context->scan_active || context->association_active ||
        runtime->owner->poisoned || runtime->fifo->poisoned ||
        runtime->owner->pending_active || runtime->owner->ids.active_uid ||
        runtime->owner->generation != context->generation ||
        runtime->fifo->generation != context->generation ||
        context->host->lock.ss_Owner == FindTask(NULL) ||
        wifi_owner_stopping(context)) return FALSE;
    control = runtime->control;
    generation = context->generation;
    context->first_join_pending = FALSE;
    started = wifi_owner_now(context);
    context->association_started = started;
    context->association_cancel = NULL;
    context->association_active = TRUE;
    runtime->scanning = TRUE;
    runtime->servicing = FALSE;
    base->associated = FALSE;
    base->link_state = P4_WIFI_LINK_UNKNOWN;
    p4host_zero(&base->confirmed_ap, sizeof(base->confirmed_ap));
    p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    control->status = -1;
    context->accepted_profile = 0;
    context->accepted_generation = 0;
    context->accepted_revision = 0;
    p4host_zero(&context->accepted_ap, sizeof(context->accepted_ap));
    if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
            runtime->checksum, 283u,
            wifi_owner_remaining(context, started, 8000000UL)) &&
        (control->status != 0x300f || runtime->owner->poisoned ||
         runtime->fifo->poisoned)) goto finish;
    for (polls = 0; polls < 500 && !wifi_owner_stopping(context); ++polls) {
        revision = context->link_observation.revision;
        if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
                runtime->checksum, 294u,
                wifi_owner_remaining(context, started, 8000000UL))) goto finish;
        if (context->link_observation.revision != revision) {
            wifi_yield(context);
            continue;
        }
        if (control->ap_info.status == 0x300f) {
            wait = wifi_owner_remaining(context, started, 8000000UL);
            if (wait > P4_HOSTED_OWNER_MAX_ACQUIRE_US)
                wait = P4_HOSTED_OWNER_MAX_ACQUIRE_US;
            if (!wait || !wifi_owner_acquire(context, wait)) goto finish;
            succeeded = wifi_tx_session(context, generation) &&
                !runtime->owner->poisoned && !runtime->fifo->poisoned &&
                context->link_observation.generation == generation &&
                context->link_observation.revision == revision &&
                wifi_owner_remaining(context, started, 8000000UL);
            wifi_owner_release(context);
            if (wifi_owner_stopping(context)) succeeded = FALSE;
            if (succeeded) base->link_state = P4_WIFI_LINK_DOWN;
            goto finish;
        }
        if (control->ap_info.status != 0) goto finish;
        wifi_yield(context);
    }
finish:
    if (!succeeded)
        p4_hosted_owner_cancel(runtime->owner, runtime->fifo, generation);
    p4host_zero(&control->sta_config, sizeof(control->sta_config));
    p4host_zero(control->request, sizeof(control->request));
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    context->association_active = FALSE;
    context->association_started = 0;
    runtime->scanning = FALSE;
    runtime->servicing = TRUE;
    return succeeded;
}

static BOOL wifi_maintenance_normal_poll(ULONG state)
{
    return state == P4_WIFI_MAINT_IDLE || state == P4_WIFI_MAINT_RELEASED ||
           state == P4_WIFI_MAINT_REQUESTED;
}

/* Also used at owner teardown: a failed/expired handoff is not permission to
 * issue protocol cleanup or CLOSE against a potentially rebooting C6. */
static BOOL wifi_maintenance_cleanup_allowed(struct P4WifiBase *base)
{
    return base->maintenance_fence_mode == 0;
}

/* client_lock held; never reset the monotonic nonce counter. */
static void wifi_maintenance_discovery_clear(struct wifi_device_runtime *runtime,
                                             ULONG state)
{
    struct wifi_owner_control *control;
    if (!runtime || !runtime->control) return;
    control = runtime->control;
    p4host_zero(&control->discovery_result, sizeof(control->discovery_result));
    p4host_zero(&control->discovery_decoded, sizeof(control->discovery_decoded));
    p4host_zero(control->discovery_response, sizeof(control->discovery_response));
    control->discovery_token = 0;
    control->discovery_state = state;
}

typedef char wifi_discovery_wire_capacity_matches[
    P4_WIFI_DISCOVERY_MAX == BOARD_DISCOVERY_WIRE_MAX ? 1 : -1];

static BOOL wifi_discovery_output_valid(struct P4WifiBase *base,
    struct wifi_device_runtime *runtime, struct p4_wifi_discovery_result *output)
{
    const void *objects[] = {base, runtime, runtime->context, runtime->owner,
        runtime->control, runtime->fifo, runtime->context->host, runtime->tx,
        runtime->init, base->callbacks};
    const size_t sizes[] = {sizeof(*base), sizeof(*runtime),
        sizeof(*runtime->context), sizeof(*runtime->owner),
        sizeof(*runtime->control), sizeof(*runtime->fifo),
        sizeof(*runtime->context->host), sizeof(*runtime->tx),
        sizeof(*runtime->init), sizeof(*base->callbacks)};
    uintptr_t start = (uintptr_t)output, end;
    unsigned i;
    if (!output || sizeof(*output) > UINTPTR_MAX - start) return FALSE;
    end = start + sizeof(*output);
    for (i = 0; i < sizeof(objects) / sizeof(objects[0]); ++i) {
        uintptr_t first = (uintptr_t)objects[i];
        if (!objects[i]) continue;
        if (sizes[i] > UINTPTR_MAX - first ||
            (start < first + sizes[i] && first < end)) return FALSE;
    }
    return TRUE;
}

/* Does not touch SDIO. This is a host-session fence, not C6 reset attestation. */
static BOOL wifi_discovery_session_valid(struct P4WifiBase *base,
                                         struct wifi_device_runtime *runtime)
{
    return base->ready && runtime && runtime->context &&
        runtime->context->host && runtime->control && runtime->owner &&
        runtime->fifo && runtime->init && base->owner_task &&
        !runtime->owner->poisoned && !runtime->fifo->poisoned &&
        runtime->context->generation != 0 &&
        runtime->owner->generation == runtime->context->generation &&
        runtime->fifo->generation == runtime->context->generation &&
        runtime->context->host->generation == runtime->context->generation &&
        !runtime->context->host->dma_faulted;
}

/* The private OTA caller must not overwrite or borrow any owner/control
 * storage through its input/status spans. All scratch lives in heap control. */
static BOOL wifi_ota_span_valid(struct P4WifiBase *base,
    struct wifi_device_runtime *runtime, const void *span, size_t size)
{
    const void *objects[] = {base, runtime, runtime->context, runtime->owner,
        runtime->control, runtime->fifo, runtime->context->host, runtime->tx,
        runtime->init, base->callbacks};
    const size_t sizes[] = {sizeof(*base), sizeof(*runtime),
        sizeof(*runtime->context), sizeof(*runtime->owner),
        sizeof(*runtime->control), sizeof(*runtime->fifo),
        sizeof(*runtime->context->host), sizeof(*runtime->tx),
        sizeof(*runtime->init), sizeof(*base->callbacks)};
    uintptr_t start = (uintptr_t)span, end;
    unsigned i;
    if (!span || !size || size > UINTPTR_MAX - start) return FALSE;
    end = start + size;
    for (i = 0; i < sizeof(objects) / sizeof(objects[0]); ++i) {
        uintptr_t first = (uintptr_t)objects[i];
        if (!objects[i]) continue;
        if (sizes[i] > UINTPTR_MAX - first ||
            (start < first + sizes[i] && first < end)) return FALSE;
    }
    return TRUE;
}

static BOOL wifi_ota_spans_disjoint(const void *first, size_t first_size,
                                  const void *second, size_t second_size)
{
    uintptr_t a = (uintptr_t)first, b = (uintptr_t)second;
    return first_size <= UINTPTR_MAX - a && second_size <= UINTPTR_MAX - b &&
        (a + first_size <= b || b + second_size <= a);
}

enum p4_board_update_call_result p4_wifi_owner_ota_exchange(
    struct P4WifiBase *base, uint32_t token, uint32_t generation,
    uint32_t request_id, const uint8_t *data, size_t data_size,
    uint32_t image_size, const struct p4_board_update_gates *gates,
    uint32_t timeout_us, int32_t *remote_status)
{
    struct wifi_device_runtime *runtime;
    struct wifi_probe_context *context;
    struct wifi_owner_control *control;
    struct p4_hosted_rpc rpc;
    uint32_t uid = 0;
    ULONG started, remaining, lease;
    size_t written = 0;
    int encoded, exchanged;
    int32_t status;
    /* Same local ceiling as the engine, not inferred live slot capacity. */
    if (!base || base != wifi_resource_base || !token || !generation || !image_size ||
        image_size > P4_BOARD_UPDATE_MAX_IMAGE_SIZE || !timeout_us ||
        timeout_us > P4_HOSTED_OWNER_MAX_EXCHANGE_US ||
        request_id < 272u || request_id > 274u ||
        base->owner_task != FindTask(NULL) ||
        base->client_lock.ss_Owner != FindTask(NULL) ||
        wifi_ota_update_enabled != TRUE ||
        base->maintenance_token != token || !base->maintenance_task ||
        base->maintenance_task == base->owner_task ||
        base->maintenance_state != P4_WIFI_MAINT_ACTIVE)
        return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
    runtime = base->runtime;
    if (!wifi_discovery_session_valid(base, runtime) ||
        runtime->context->generation != generation ||
        !runtime->context->host->now_us ||
        runtime->context->host->lock.ss_Owner == FindTask(NULL) ||
        runtime->scanning || runtime->owner->pending_active ||
        runtime->owner->partial_active || runtime->owner->ids.active_uid ||
        runtime->fifo->busy ||
        runtime->control->discovery_state == P4_WIFI_DISCOVERY_REQUESTED ||
        runtime->control->ota_closed ||
        runtime->init->chip_id != P4_HOSTED_INIT_CHIP_ESP32C6 ||
        (runtime->init->present & (P4_HOSTED_INIT_HAS_CHIP_ID |
            P4_HOSTED_INIT_HAS_CAPABILITIES)) !=
            (P4_HOSTED_INIT_HAS_CHIP_ID | P4_HOSTED_INIT_HAS_CAPABILITIES) ||
        !(runtime->init->capabilities & P4_HOSTED_INIT_CAP_WLAN_SDIO) ||
        ((uintptr_t)remote_status % sizeof(*remote_status)) != 0u ||
        !wifi_ota_span_valid(base, runtime, gates, sizeof(*gates)) ||
        !wifi_ota_span_valid(base, runtime, remote_status, sizeof(*remote_status)) ||
        !wifi_ota_spans_disjoint(gates, sizeof(*gates), remote_status,
                                 sizeof(*remote_status)))
        return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
    if (gates->manifest_accepted != 1u || gates->inspection_passed != 1u ||
        gates->recovery_verified != 1u || gates->target_compatible != 1u)
        return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
    context = runtime->context;
    control = runtime->control;
    started = context->host->now_us();
    remaining = wifi_owner_remaining(context, base->maintenance_started,
                                     P4_WIFI_MAINT_LEASE_US);
    if (!remaining) return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
    if (request_id == 272u) {
        if (data || data_size ||
            (base->maintenance_fence_mode &&
             !(control->ota_engine_active == 1u &&
               base->maintenance_fence_mode == P4_WIFI_MAINT_FENCE_INCOMPLETE)) ||
            control->ota_token || control->ota_generation ||
            control->ota_image_size || control->ota_begin_acknowledged ||
            control->ota_acknowledged_bytes)
            return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
    } else {
        if ((base->maintenance_fence_mode != P4_WIFI_MAINT_FENCE_INCOMPLETE &&
             !(request_id == 274u && control->ota_engine_active == 1u &&
               base->maintenance_fence_mode == P4_WIFI_MAINT_FENCE_COMMIT_UNKNOWN)) ||
            control->ota_token != token || control->ota_generation != generation ||
            control->ota_image_size != image_size ||
            control->ota_begin_acknowledged != 1u ||
            control->ota_acknowledged_bytes > image_size)
            return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
        if (request_id == 273u) {
            if (!data_size || data_size > P4_HOSTED_OTA_MAX_WRITE_SIZE ||
                data_size > image_size - control->ota_acknowledged_bytes ||
                !wifi_ota_span_valid(base, runtime, data, data_size) ||
                !wifi_ota_spans_disjoint(data, data_size, gates, sizeof(*gates)) ||
                !wifi_ota_spans_disjoint(data, data_size, remote_status,
                                         sizeof(*remote_status)))
                return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
        } else if (data || data_size ||
                   control->ota_acknowledged_bytes != image_size)
            return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
    }
    /* From here any failure closes this attempt. Arm BEFORE UID reservation,
     * encoding or transport: finalization may never run after budget failure. */
    if (request_id == 272u) {
        base->maintenance_fence_mode = P4_WIFI_MAINT_FENCE_INCOMPLETE;
        base->associated = FALSE;
        control->ota_token = token;
        control->ota_generation = generation;
        control->ota_image_size = image_size;
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
    } else if (request_id == 274u)
        base->maintenance_fence_mode = P4_WIFI_MAINT_FENCE_COMMIT_UNKNOWN;
    if (!p4_hosted_request_ids_reserve(&runtime->owner->ids, generation,
                                      request_id, &uid)) goto failed;
    p4host_zero(&control->result, sizeof(control->result));
    if (request_id == 272u)
        encoded = p4_hosted_ota_begin_request(uid, control->request,
            sizeof(control->request), &written);
    else if (request_id == 273u)
        encoded = p4_hosted_ota_write_request(uid, data, data_size,
            control->request, sizeof(control->request), &written);
    else
        encoded = p4_hosted_ota_end_request(uid, control->request,
            sizeof(control->request), &written);
    remaining = wifi_owner_remaining(context, started, timeout_us);
    lease = wifi_owner_remaining(context, base->maintenance_started,
                                 P4_WIFI_MAINT_LEASE_US);
    if (remaining > lease) remaining = lease;
    exchanged = encoded && remaining &&
        p4_hosted_owner_exchange_ota(runtime->owner, runtime->fifo,
            &control->ops, generation, runtime->checksum, control->request,
            written, remaining, &control->result);
    p4host_zero(control->request, sizeof(control->request));
    if (!exchanged) {
        (void)wifi_owner_finish_unsubmitted_reservation(runtime->owner,
            runtime->fifo, generation, uid, request_id, control->result.submitted);
        goto failed;
    }
    rpc.msg_type = runtime->owner->reply.msg_type;
    rpc.msg_id = runtime->owner->reply.msg_id;
    rpc.uid = runtime->owner->reply.uid;
    rpc.payload = runtime->owner->reply.payload;
    rpc.payload_size = runtime->owner->reply.payload_size;
    if (!p4_hosted_ota_status_response(&rpc, request_id, uid, &status)) goto failed;
    *remote_status = status;
    if (status) {
        control->ota_closed = 1u;
        return P4_BOARD_UPDATE_CALL_REJECTED;
    }
    if (request_id == 272u) control->ota_begin_acknowledged = 1u;
    else if (request_id == 273u)
        control->ota_acknowledged_bytes += (ULONG)data_size;
    else {
        base->maintenance_fence_mode = P4_WIFI_MAINT_FENCE_WAIT_REBOOT;
        control->ota_closed = 1u;
    }
    /* Preserve a decoded ACK even if late, but never allow another command.
     * The aggregate engine must separately report its timing/handoff failure. */
    if (!wifi_owner_remaining(context, started, timeout_us) ||
        !wifi_owner_remaining(context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US) ||
        !wifi_discovery_session_valid(base, runtime) ||
        runtime->context->generation != generation)
        control->ota_closed = 1u;
    return P4_BOARD_UPDATE_CALL_ACKNOWLEDGED;
failed:
    control->ota_closed = 1u;
    p4host_zero(control->request, sizeof(control->request));
    return P4_BOARD_UPDATE_CALL_AMBIGUOUS;
}

int p4_wifi_owner_ota_finish(struct P4WifiBase *base, uint32_t token,
    uint32_t generation, enum p4_board_update_finish_mode mode,
    uint32_t timeout_us)
{
    struct wifi_device_runtime *runtime;
    struct wifi_probe_context *context;
    struct wifi_owner_control *control;
    ULONG native_mode, started, remaining, lease, wait;
    BOOL confirmed;
    /* Engine enums start at NONE/NO_BEGIN; ABI modes start at INCOMPLETE. */
    switch (mode) {
    case P4_BOARD_UPDATE_FINISH_NO_BEGIN: native_mode = 0; break;
    case P4_BOARD_UPDATE_FINISH_INCOMPLETE:
        native_mode = P4_WIFI_MAINT_FENCE_INCOMPLETE; break;
    case P4_BOARD_UPDATE_FINISH_COMMIT_UNKNOWN:
        native_mode = P4_WIFI_MAINT_FENCE_COMMIT_UNKNOWN; break;
    case P4_BOARD_UPDATE_FINISH_WAIT_REBOOT:
        native_mode = P4_WIFI_MAINT_FENCE_WAIT_REBOOT; break;
    default: return -1;
    }
    if (!base || base != wifi_resource_base || !token || !generation ||
        !timeout_us || timeout_us > P4_HOSTED_OWNER_MAX_EXCHANGE_US ||
        base->owner_task != FindTask(NULL) ||
        base->client_lock.ss_Owner != FindTask(NULL) ||
        base->maintenance_token != token || !base->maintenance_task ||
        base->maintenance_task == base->owner_task ||
        base->maintenance_state != P4_WIFI_MAINT_ACTIVE)
        return -1;
    runtime = base->runtime;
    if (!runtime || !runtime->context || !runtime->context->host ||
        !runtime->context->host->now_us || !runtime->control ||
        !runtime->owner || !runtime->fifo ||
        runtime->context->generation != generation ||
        runtime->context->host->lock.ss_Owner == FindTask(NULL)) return -1;
    context = runtime->context;
    control = runtime->control;
    /* Never let the engine downgrade or invent an END acknowledgement. */
    if (base->maintenance_fence_mode != native_mode &&
        (base->maintenance_fence_mode ||
         native_mode != P4_WIFI_MAINT_FENCE_INCOMPLETE)) return -1;
    if (!native_mode && (control->ota_token || control->ota_generation ||
        control->ota_image_size || control->ota_begin_acknowledged ||
        control->ota_acknowledged_bytes || control->ota_closed)) return -1;
    if (native_mode &&
        ((control->ota_token && (control->ota_token != token ||
            control->ota_generation != generation || !control->ota_image_size ||
            control->ota_image_size > P4_BOARD_UPDATE_MAX_IMAGE_SIZE ||
            control->ota_acknowledged_bytes > control->ota_image_size)) ||
         (!control->ota_token && (control->ota_generation ||
            control->ota_image_size || control->ota_begin_acknowledged ||
            control->ota_acknowledged_bytes)))) return -1;
    if (native_mode >= P4_WIFI_MAINT_FENCE_COMMIT_UNKNOWN &&
        (!control->ota_token || control->ota_begin_acknowledged != 1u ||
         control->ota_acknowledged_bytes != control->ota_image_size)) return -1;
    /* A BEGIN refused locally can still have been classified as attempted
     * by the engine. Conservatively arm its obligation before any failure. */
    if (native_mode) {
        base->maintenance_fence_mode = native_mode;
        control->ota_closed = 1u;
        base->associated = FALSE;
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
    }
    started = context->host->now_us();
    remaining = wifi_owner_remaining(context, started, timeout_us);
    lease = wifi_owner_remaining(context, base->maintenance_started,
                                 P4_WIFI_MAINT_LEASE_US);
    if (remaining > lease) remaining = lease;
    if (!remaining || !wifi_discovery_session_valid(base, runtime) ||
        runtime->owner->pending_active || runtime->owner->partial_active ||
        runtime->owner->ids.active_uid || runtime->fifo->busy ||
        runtime->scanning ||
        control->discovery_state == P4_WIFI_DISCOVERY_REQUESTED ||
        wifi_owner_stopping(context)) goto failed;
    if (!native_mode) {
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_IDLE);
        base->maintenance_state = P4_WIFI_MAINT_RELEASING;
        if (remaining > 8000000UL) remaining = 8000000UL;
        if (!wifi_owner_request(context, runtime->owner, control, runtime->fifo,
                runtime->checksum, 280u, remaining) ||
            !wifi_discovery_session_valid(base, runtime) ||
            !wifi_owner_remaining(context, started, timeout_us) ||
            !wifi_owner_remaining(context, base->maintenance_started,
                                  P4_WIFI_MAINT_LEASE_US) ||
            wifi_owner_stopping(context)) goto failed;
        base->maintenance_state = P4_WIFI_MAINT_RELEASED;
        if (base->client && base->callbacks)
            base->callbacks->ready(base->client, base->mac);
        wifi_hci_ready(base);
        if (!wifi_owner_remaining(context, started, timeout_us) ||
            !wifi_owner_remaining(context, base->maintenance_started,
                                  P4_WIFI_MAINT_LEASE_US)) goto failed;
        return 0;
    }
    base->maintenance_state = P4_WIFI_MAINT_FENCING;
    wait = remaining < P4_HOSTED_OWNER_MAX_ACQUIRE_US
        ? remaining : P4_HOSTED_OWNER_MAX_ACQUIRE_US;
    if (!wifi_owner_acquire(context, wait)) goto failed;
    confirmed = wifi_tx_session(context, generation) &&
        wifi_discovery_session_valid(base, runtime) &&
        wifi_owner_remaining(context, started, timeout_us) &&
        wifi_owner_remaining(context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US) &&
        !wifi_owner_stopping(context);
    if (confirmed) {
        /* Linearize the handoff while the checked host epoch is still held. */
        base->ready = FALSE;
        base->maintenance_state = P4_WIFI_MAINT_FENCED;
    }
    wifi_owner_release(context);
    if (!confirmed || !wifi_owner_remaining(context, started, timeout_us) ||
        !wifi_owner_remaining(context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US)) goto failed;
    return 0;
failed:
    base->maintenance_state = P4_WIFI_MAINT_FAILED;
    base->associated = FALSE;
    wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
    return -1;
}

struct wifi_ota_engine_context {
    struct P4WifiBase *base;
    struct wifi_device_runtime *runtime;
    struct p4_wifi_owner_ota_job job;
    uint32_t token, generation, started;
    unsigned clock_started;
};

static int wifi_ota_engine_clock(void *opaque, uint32_t *now)
{
    struct wifi_ota_engine_context *c = opaque;
    if (!now || c->base->owner_task != FindTask(NULL) ||
        c->runtime->context->generation != c->generation ||
        !c->runtime->context->host->now_us) return 0;
    /* Include the earlier request/quiescence; never renew time at engine entry. */
    *now = c->clock_started ? c->runtime->context->host->now_us() : c->started;
    c->clock_started = 1u;
    return 1;
}

static int wifi_ota_engine_cancelled(void *opaque)
{
    struct wifi_ota_engine_context *c = opaque;
    return wifi_owner_stopping(c->runtime->context) ||
        c->job.cancelled(c->job.source_context) != 0;
}

static int wifi_ota_engine_acquire(void *opaque, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    /* The owner is already quiesced. This validates ownership, not a recursive
     * requester queue/poll operation or another Stop/lease clock. */
    return !timeout || c->base->maintenance_state != P4_WIFI_MAINT_ACTIVE ||
        c->base->maintenance_token != c->token ||
        !wifi_discovery_session_valid(c->base, c->runtime) ||
        !wifi_owner_remaining(c->runtime->context, c->started,
                              c->job.total_budget_us) ? -1 : 0;
}

static int wifi_ota_engine_source(void *opaque, uint32_t size, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    return !timeout || size != c->job.image_size ||
        c->job.source_held(c->job.source_context) != 1 ? -1 : 0;
}

static int wifi_ota_engine_read(void *opaque, uint32_t offset,
    uint8_t *destination, size_t capacity, size_t *actual, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    size_t available, i;
    if (!timeout || !actual || !destination || offset > c->job.image_size ||
        capacity > P4_BOARD_UPDATE_CHUNK_SIZE ||
        c->job.source_held(c->job.source_context) != 1) return -1;
    available = c->job.image_size - offset;
    if (available > capacity) available = capacity;
    for (i = 0; i < available; ++i) destination[i] = c->job.image[offset + i];
    *actual = available;
    return 0;
}

static enum p4_board_update_call_result wifi_ota_engine_begin(void *opaque,
    uint32_t size, int32_t *status, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    /* Before even the native entry's local preflight: the engine has already
     * classified BEGIN as attempted, and expiry may skip finalization. */
    c->base->maintenance_fence_mode = P4_WIFI_MAINT_FENCE_INCOMPLETE;
    c->base->associated = FALSE;
    wifi_maintenance_discovery_clear(c->runtime, P4_WIFI_DISCOVERY_FAILED);
    return p4_wifi_owner_ota_exchange(c->base, c->token, c->generation, 272u,
        NULL, 0u, size, &c->job.gates, timeout, status);
}

static enum p4_board_update_call_result wifi_ota_engine_write(void *opaque,
    const uint8_t *bytes, size_t count, int32_t *status, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    return p4_wifi_owner_ota_exchange(c->base, c->token, c->generation, 273u,
        bytes, count, c->job.image_size, &c->job.gates, timeout, status);
}

static enum p4_board_update_call_result wifi_ota_engine_end(void *opaque,
    int32_t *status, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    c->base->maintenance_fence_mode = P4_WIFI_MAINT_FENCE_COMMIT_UNKNOWN;
    return p4_wifi_owner_ota_exchange(c->base, c->token, c->generation, 274u,
        NULL, 0u, c->job.image_size, &c->job.gates, timeout, status);
}

static int wifi_ota_engine_finish(void *opaque,
    enum p4_board_update_finish_mode mode, uint32_t timeout)
{
    struct wifi_ota_engine_context *c = opaque;
    return p4_wifi_owner_ota_finish(c->base, c->token, c->generation, mode, timeout);
}

/* Engine acquisition validates a lease we already own. Its early gate/cancel/
 * clock exits therefore still need a native disposition. Never issue a late
 * restart or grant a fresh finish reserve after the original deadline. */
static void wifi_ota_engine_finish_unclaimed(struct wifi_ota_engine_context *c,
    struct p4_board_update_result *result)
{
    uint32_t elapsed, remaining;
    result->lease_acquired = 1u;
    result->finish_mode = P4_BOARD_UPDATE_FINISH_NO_BEGIN;
    result->lease_release_status = -1;
    elapsed = c->runtime->context->host->now_us() - c->started;
    result->elapsed_us = elapsed;
    if (result->budget_error == P4_BOARD_UPDATE_BUDGET_CLOCK || elapsed > INT32_MAX) {
        result->budget_error = P4_BOARD_UPDATE_BUDGET_CLOCK;
    } else if (elapsed >= c->job.total_budget_us) {
        result->budget_error = P4_BOARD_UPDATE_BUDGET_TIMEOUT;
    } else {
        remaining = c->job.total_budget_us - elapsed;
        if (remaining > c->job.max_call_us) remaining = c->job.max_call_us;
        result->lease_release_called = 1u;
        result->lease_release_status = wifi_ota_engine_finish(c,
            P4_BOARD_UPDATE_FINISH_NO_BEGIN, remaining);
        elapsed = c->runtime->context->host->now_us() - c->started;
        result->elapsed_us = elapsed;
        if (elapsed > INT32_MAX) result->budget_error = P4_BOARD_UPDATE_BUDGET_CLOCK;
        else if (elapsed >= c->job.total_budget_us)
            result->budget_error = P4_BOARD_UPDATE_BUDGET_TIMEOUT;
        if (result->budget_error != P4_BOARD_UPDATE_BUDGET_OK)
            result->lease_release_status = -1;
    }
    if (!result->lease_release_called || result->lease_release_status) {
        c->base->maintenance_state = P4_WIFI_MAINT_FAILED;
        c->base->associated = FALSE;
        wifi_maintenance_discovery_clear(c->runtime, P4_WIFI_DISCOVERY_FAILED);
    }
}

enum p4_board_update_status p4_wifi_owner_ota_run(struct P4WifiBase *base,
    uint32_t token, uint32_t generation, const struct p4_wifi_owner_ota_job *job,
    struct p4_board_update_result *result)
{
    struct wifi_device_runtime *runtime;
    struct wifi_ota_engine_context context_storage, *c = &context_storage;
    struct p4_board_update_plan plan;
    uint8_t scratch[P4_BOARD_UPDATE_CHUNK_SIZE];
    enum p4_board_update_status status;
    unsigned span_index;
    /* Refuse before touching caller output or owner state. No public ABI
     * dispatch exists; release gates remain disabled in production builds. */
    if (!base || base != wifi_resource_base || !job || !result || !token ||
        (uintptr_t)job % __alignof__(*job) ||
        (uintptr_t)result % __alignof__(*result) ||
        !generation || base->owner_task != FindTask(NULL) ||
        base->client_lock.ss_Owner != FindTask(NULL) ||
        wifi_ota_update_enabled != TRUE ||
        base->maintenance_state != P4_WIFI_MAINT_ACTIVE ||
        base->maintenance_token != token || !base->maintenance_task ||
        base->maintenance_task == base->owner_task || base->maintenance_fence_mode)
        return P4_BOARD_UPDATE_INVALID_INPUT;
    runtime = base->runtime;
    if (!wifi_discovery_session_valid(base, runtime) ||
        runtime->context->generation != generation ||
        !runtime->context->host->now_us ||
        runtime->context->host->lock.ss_Owner == FindTask(NULL) ||
        !wifi_ota_span_valid(base, runtime, job, sizeof(*job)) ||
        !wifi_ota_span_valid(base, runtime, result, sizeof(*result)) ||
        !wifi_ota_spans_disjoint(job, sizeof(*job), result, sizeof(*result)))
        return P4_BOARD_UPDATE_INVALID_INPUT;
    if (!job->image_size || job->image_size > P4_BOARD_UPDATE_MAX_IMAGE_SIZE ||
        !job->total_budget_us || job->total_budget_us > P4_WIFI_MAINT_LEASE_US ||
        !job->finish_reserve_us || job->finish_reserve_us >= job->total_budget_us ||
        !job->max_call_us || job->max_call_us > P4_BOARD_UPDATE_MAX_CALL_US ||
        !job->source_held || !job->cancelled ||
        !wifi_ota_span_valid(base, runtime, job->image, job->image_size) ||
        !wifi_ota_spans_disjoint(job->image, job->image_size, job, sizeof(*job)) ||
        !wifi_ota_spans_disjoint(job->image, job->image_size, result, sizeof(*result)) ||
        !job->source_context || !job->source_context_size ||
        !wifi_ota_span_valid(base, runtime, job->source_context, job->source_context_size) ||
        !wifi_ota_spans_disjoint(job->source_context, job->source_context_size,
                                job, sizeof(*job)) ||
        !wifi_ota_spans_disjoint(job->source_context, job->source_context_size,
                                result, sizeof(*result)) ||
        !wifi_ota_spans_disjoint(job->source_context, job->source_context_size,
                                job->image, job->image_size) ||
        runtime->control->ota_engine_active || runtime->control->ota_closed ||
        runtime->control->ota_token || runtime->control->ota_generation ||
        runtime->control->ota_image_size || runtime->control->ota_begin_acknowledged ||
        runtime->control->ota_acknowledged_bytes ||
        runtime->control->discovery_state == P4_WIFI_DISCOVERY_REQUESTED ||
        runtime->scanning || runtime->owner->pending_active ||
        runtime->owner->partial_active || runtime->owner->ids.active_uid || runtime->fifo->busy)
        return P4_BOARD_UPDATE_INVALID_INPUT;
    {
        const void *spans[] = {job, result, job->image, job->source_context};
        const size_t sizes[] = {sizeof(*job), sizeof(*result), job->image_size,
                                job->source_context_size};
        /* The engine must initialize result; its alias-refusal path intentionally
         * leaves it unchanged. Exclude our mutable temporary objects first so
         * no later code interprets an uninitialized refusal result. */
        for (span_index = 0; span_index < sizeof(spans) / sizeof(spans[0]); ++span_index)
            if (!wifi_ota_spans_disjoint(spans[span_index], sizes[span_index], c, sizeof(*c)) ||
                !wifi_ota_spans_disjoint(spans[span_index], sizes[span_index], &plan, sizeof(plan)) ||
                !wifi_ota_spans_disjoint(spans[span_index], sizes[span_index], scratch, sizeof(scratch)))
                return P4_BOARD_UPDATE_INVALID_INPUT;
    }
    /* Synchronous fixed-size context: no allocation failure can strand an
     * accepted already-ACTIVE lease. Atomic admission refusals above leave
     * ownership with the original requester, which must release its token. */
    p4host_zero(c, sizeof(*c));
    c->base = base;
    c->runtime = runtime;
    c->job = *job;
    c->token = token;
    c->generation = generation;
    c->started = base->maintenance_started;
    p4host_zero(&plan, sizeof(plan));
    plan.image_size = c->job.image_size;
    plan.total_budget_us = c->job.total_budget_us;
    plan.finish_reserve_us = c->job.finish_reserve_us;
    plan.max_call_us = c->job.max_call_us;
    plan.gates = c->job.gates;
    plan.reader.context = c;
    plan.reader.context_size = sizeof(*c);
    plan.reader.read = wifi_ota_engine_read;
    plan.ops.context = c;
    plan.ops.context_size = sizeof(*c);
    plan.ops.clock_us = wifi_ota_engine_clock;
    plan.ops.acquire_maintenance = wifi_ota_engine_acquire;
    plan.ops.finish_maintenance = wifi_ota_engine_finish;
    plan.ops.revalidate_source = wifi_ota_engine_source;
    plan.ops.is_cancelled = wifi_ota_engine_cancelled;
    plan.ops.begin = wifi_ota_engine_begin;
    plan.ops.write = wifi_ota_engine_write;
    plan.ops.end = wifi_ota_engine_end;
    plan.scratch = scratch;
    plan.scratch_size = sizeof(scratch);
    runtime->control->ota_engine_active = 1u;
    status = p4_board_update_run(&plan, result);
    if (!result->lease_acquired)
        wifi_ota_engine_finish_unclaimed(c, result);
    /* Budget/clock failure can deliberately skip finalization. Retain the
     * earlier obligation without any late RPC, replay or cleanup. */
    if (result->begin_attempted && base->maintenance_state == P4_WIFI_MAINT_ACTIVE) {
        runtime->control->ota_closed = 1u;
        base->maintenance_state = P4_WIFI_MAINT_FAILED;
        base->associated = FALSE;
    }
    runtime->control->ota_engine_active = 0u;
    p4host_zero(scratch, sizeof(scratch));
    p4host_zero(c, sizeof(*c));
    return status;
}

static BOOL wifi_maintenance_discover(struct P4WifiBase *base, ULONG token)
{
    struct wifi_device_runtime *runtime;
    BOOL accepted = FALSE;
    if (!base || !token || !AttemptSemaphore(&base->client_lock)) return FALSE;
    runtime = base->runtime;
    if (base->maintenance_token == token &&
        base->maintenance_task == FindTask(NULL) &&
        base->owner_task != FindTask(NULL) &&
        base->maintenance_state == P4_WIFI_MAINT_ACTIVE &&
        !base->maintenance_fence_mode &&
        wifi_discovery_session_valid(base, runtime) &&
        wifi_owner_remaining(runtime->context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US) &&
        runtime->control->discovery_state != P4_WIFI_DISCOVERY_REQUESTED &&
        runtime->control->discovery_nonce != UINT32_MAX) {
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_REQUESTED);
        ++runtime->control->discovery_nonce;
        runtime->control->discovery_token = token;
        accepted = TRUE;
    }
    ReleaseSemaphore(&base->client_lock);
    return accepted;
}

static ULONG wifi_maintenance_discovery_poll(struct P4WifiBase *base, ULONG token,
                                             struct p4_wifi_discovery_result *out)
{
    struct wifi_device_runtime *runtime;
    ULONG state = P4_WIFI_DISCOVERY_FAILED;
    if (!base || !token) return state;
    if (!AttemptSemaphore(&base->client_lock)) return P4_WIFI_DISCOVERY_BUSY;
    runtime = base->runtime;
    if (base->maintenance_token == token &&
        base->maintenance_task == FindTask(NULL) &&
        base->maintenance_state == P4_WIFI_MAINT_ACTIVE &&
        !base->maintenance_fence_mode) {
        if (!wifi_discovery_session_valid(base, runtime) ||
            !wifi_owner_remaining(runtime->context, base->maintenance_started,
                                  P4_WIFI_MAINT_LEASE_US)) {
            wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
            base->maintenance_state = P4_WIFI_MAINT_FAILED;
            base->associated = FALSE;
        } else {
            state = runtime->control->discovery_state;
            if (state == P4_WIFI_DISCOVERY_READY) {
                if (runtime->control->discovery_token != token ||
                    runtime->control->discovery_result.token != token ||
                    runtime->control->discovery_result.generation !=
                        runtime->context->generation ||
                    !runtime->control->discovery_result.uid ||
                    !runtime->control->discovery_result.nonce ||
                    runtime->control->discovery_result.nonce !=
                        runtime->control->discovery_nonce ||
                    runtime->control->discovery_result.inventory_size >
                        P4_WIFI_DISCOVERY_MAX ||
                    !wifi_discovery_output_valid(base, runtime, out))
                    state = P4_WIFI_DISCOVERY_FAILED;
                else CopyMem(&runtime->control->discovery_result, out,
                              sizeof(*out));
            }
        }
    }
    ReleaseSemaphore(&base->client_lock);
    return state;
}

/* Owner-only with client_lock held. All large scratch is in heap control.
 * Final publication is fenced by a fresh shared-host acquisition and lease. */
static int wifi_maintenance_discovery_service(struct P4WifiBase *base,
                                             struct wifi_device_runtime *runtime)
{
    struct wifi_probe_context *context = runtime->context;
    struct wifi_owner_control *control = runtime->control;
    struct p4_hosted_rpc rpc;
    ULONG started, token, generation, remaining, wait;
    uint32_t uid = 0;
    size_t written = 0, inventory_size = 0;
    int exchanged;
    if (control->discovery_state != P4_WIFI_DISCOVERY_REQUESTED) return 1;
    token = control->discovery_token;
    generation = context->generation;
    if (base->owner_task != FindTask(NULL) ||
        base->client_lock.ss_Owner != FindTask(NULL) ||
        base->maintenance_fence_mode ||
        !wifi_discovery_session_valid(base, runtime) ||
        context->host->lock.ss_Owner == FindTask(NULL) ||
        token != base->maintenance_token || !token ||
        base->maintenance_state != P4_WIFI_MAINT_ACTIVE ||
        !wifi_owner_remaining(context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US)) goto failed;
    if (!p4_hosted_init_has_board_discovery(runtime->init)) {
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_UNSUPPORTED);
        return 1; /* Stock peers receive no speculative extension. */
    }
    started = wifi_owner_now(context);
    remaining = wifi_owner_remaining(context, base->maintenance_started,
                                     P4_WIFI_MAINT_LEASE_US);
    if (remaining > 8000000UL) remaining = 8000000UL;
    if (!remaining || runtime->owner->pending_active ||
        runtime->owner->partial_active || runtime->owner->ids.active_uid ||
        !p4_hosted_request_ids_reserve(&runtime->owner->ids, generation,
            P4_HOSTED_DISCOVERY_REQUEST_ID, &uid)) goto failed;
    p4host_zero(&control->result, sizeof(control->result));
    exchanged = p4_hosted_discovery_request(runtime->init, uid,
        control->discovery_nonce, control->request, sizeof(control->request),
        &written);
    remaining = wifi_owner_remaining(context, started, 8000000UL);
    wait = wifi_owner_remaining(context, base->maintenance_started,
                               P4_WIFI_MAINT_LEASE_US);
    if (remaining > wait) remaining = wait;
    exchanged = exchanged && remaining &&
        p4_hosted_owner_exchange_board_discovery(runtime->owner,
        runtime->fifo, &control->ops, generation, runtime->checksum,
        control->request, written, remaining, &control->result, runtime->init,
        control->discovery_nonce);
    if (!exchanged) {
        (void)wifi_owner_finish_unsubmitted_reservation(runtime->owner,
            runtime->fifo, generation, uid, P4_HOSTED_DISCOVERY_REQUEST_ID,
            control->result.submitted);
        goto failed;
    }
    rpc.msg_type = runtime->owner->reply.msg_type;
    rpc.msg_id = runtime->owner->reply.msg_id;
    rpc.uid = runtime->owner->reply.uid;
    rpc.payload = runtime->owner->reply.payload;
    rpc.payload_size = runtime->owner->reply.payload_size;
    if (!p4_hosted_rpc_encode_board_discovery(control->discovery_response,
        sizeof(control->discovery_response), &rpc, &written) ||
        !p4_hosted_discovery_response(control->discovery_response, written,
            uid, control->discovery_nonce, &control->discovery_decoded))
        goto failed;
    if (!control->discovery_decoded.status &&
        !board_discovery_encode(&control->discovery_decoded.snapshot,
            control->discovery_nonce, control->discovery_result.inventory,
            sizeof(control->discovery_result.inventory), &inventory_size))
        goto failed;
    remaining = wifi_owner_remaining(context, started, 8000000UL);
    wait = wifi_owner_remaining(context, base->maintenance_started,
                               P4_WIFI_MAINT_LEASE_US);
    if (remaining > wait) remaining = wait;
    wait = remaining < P4_HOSTED_OWNER_MAX_ACQUIRE_US
        ? remaining : P4_HOSTED_OWNER_MAX_ACQUIRE_US;
    if (!wait || !wifi_owner_acquire(context, wait)) goto failed;
    exchanged = wifi_tx_session(context, generation) &&
        wifi_discovery_session_valid(base, runtime) &&
        base->maintenance_state == P4_WIFI_MAINT_ACTIVE &&
        base->maintenance_token == token && control->discovery_token == token &&
        wifi_owner_remaining(context, started, 8000000UL) &&
        wifi_owner_remaining(context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US) &&
        !wifi_owner_stopping(context);
    if (exchanged) {
        control->discovery_result.token = token;
        control->discovery_result.generation = generation;
        control->discovery_result.uid = uid;
        control->discovery_result.nonce = control->discovery_nonce;
        control->discovery_result.remote_status = control->discovery_decoded.status;
        control->discovery_result.inventory_size = inventory_size;
        control->discovery_state = P4_WIFI_DISCOVERY_READY;
    }
    wifi_owner_release(context);
    if (!exchanged) goto failed;
    p4host_zero(control->request, sizeof(control->request));
    p4host_zero(&control->discovery_decoded, sizeof(control->discovery_decoded));
    p4host_zero(control->discovery_response, sizeof(control->discovery_response));
    return 1;
failed:
    p4_hosted_owner_cancel(runtime->owner, runtime->fifo, generation);
    p4host_zero(control->request, sizeof(control->request));
    wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
    return 0;
}

static ULONG wifi_maintenance_request(struct P4WifiBase *base)
{
    struct wifi_device_runtime *runtime;
    ULONG token = 0;
    if (!base || !AttemptSemaphore(&base->client_lock)) return 0;
    runtime = base->runtime;
    if (base->ready && runtime && runtime->context && runtime->context->host &&
        base->owner_task && base->owner_task != FindTask(NULL) &&
        (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
         base->maintenance_state == P4_WIFI_MAINT_RELEASED) &&
        base->maintenance_token != UINT32_MAX &&
        !base->maintenance_fence_mode) {
        token = ++base->maintenance_token;
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_IDLE);
        base->maintenance_task = FindTask(NULL);
        base->maintenance_started = runtime->context->host->now_us();
        base->maintenance_state = P4_WIFI_MAINT_REQUESTED;
    }
    ReleaseSemaphore(&base->client_lock);
    return token;
}

static ULONG wifi_maintenance_poll(struct P4WifiBase *base, ULONG token)
{
    struct wifi_device_runtime *runtime;
    ULONG state = P4_WIFI_MAINT_FAILED;
    if (!base || !token) return state;
    if (!AttemptSemaphore(&base->client_lock)) return P4_WIFI_MAINT_BUSY;
    if (base->maintenance_token == token &&
        base->maintenance_task == FindTask(NULL))
    {
        runtime = base->runtime;
        if (runtime && runtime->context && runtime->context->host &&
            (base->maintenance_state == P4_WIFI_MAINT_REQUESTED ||
             base->maintenance_state == P4_WIFI_MAINT_ACTIVE ||
             base->maintenance_state == P4_WIFI_MAINT_RELEASING ||
             base->maintenance_state == P4_WIFI_MAINT_FENCING) &&
            !wifi_owner_remaining(runtime->context, base->maintenance_started,
                                   P4_WIFI_MAINT_LEASE_US)) {
            base->maintenance_state = P4_WIFI_MAINT_FAILED;
            base->associated = FALSE;
            wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
        }
        state = base->maintenance_state;
    }
    ReleaseSemaphore(&base->client_lock);
    return state;
}

static BOOL wifi_maintenance_release(struct P4WifiBase *base, ULONG token)
{
    struct wifi_device_runtime *runtime;
    BOOL accepted = FALSE;
    if (!base || !token || !AttemptSemaphore(&base->client_lock)) return FALSE;
    if (base->maintenance_token == token &&
        base->maintenance_task == FindTask(NULL)) {
        if (!wifi_maintenance_cleanup_allowed(base)) {
            ReleaseSemaphore(&base->client_lock);
            return FALSE;
        }
        runtime = base->runtime;
        if (!base->ready || !runtime || !runtime->context ||
            !runtime->context->host ||
            !wifi_owner_remaining(runtime->context, base->maintenance_started,
                                   P4_WIFI_MAINT_LEASE_US)) {
            base->maintenance_state = P4_WIFI_MAINT_FAILED;
            base->associated = FALSE;
            wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
            ReleaseSemaphore(&base->client_lock);
            return FALSE;
        }
        if (base->maintenance_state == P4_WIFI_MAINT_REQUESTED) {
            wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_IDLE);
            /* Owner has not begun quiescence while another task has this lock. */
            base->maintenance_state = P4_WIFI_MAINT_RELEASED;
            accepted = TRUE;
        } else if (base->maintenance_state == P4_WIFI_MAINT_ACTIVE) {
            wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_IDLE);
            base->maintenance_state = P4_WIFI_MAINT_RELEASING;
            accepted = TRUE;
        }
    }
    ReleaseSemaphore(&base->client_lock);
    return accepted;
}

uint32_t p4_wifi_ota_submit(struct P4WifiBase *base,
    const struct p4_wifi_ota_request *request)
{
    struct wifi_device_runtime *runtime;
    uint8_t *image = NULL;
    struct p4_wifi_ota_request copy;
    ULONG token = 0;
    if (!base || base != wifi_resource_base || !request ||
        (uintptr_t)request % __alignof__(*request) ||
        !AttemptSemaphore(&base->client_lock)) return 0;
    runtime = base->runtime;
    if (wifi_ota_update_enabled != TRUE || base->owner_task == FindTask(NULL) ||
        !wifi_discovery_session_valid(base, runtime) ||
        !runtime->context->host->now_us || base->maintenance_fence_mode ||
        runtime->context->host->lock.ss_Owner == FindTask(NULL) ||
        (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
         base->maintenance_state != P4_WIFI_MAINT_RELEASED) ||
        base->maintenance_token == UINT32_MAX ||
        !wifi_ota_span_valid(base, runtime, request, sizeof(*request)) ||
        !wifi_ota_spans_disjoint(request, sizeof(*request), &wifi_ota_queue,
                               sizeof(wifi_ota_queue))) goto done;
    copy = *request;
    if (!copy.image_size || copy.image_size > P4_BOARD_UPDATE_MAX_IMAGE_SIZE ||
        !copy.total_budget_us || copy.total_budget_us > P4_WIFI_MAINT_LEASE_US ||
        !copy.finish_reserve_us || copy.finish_reserve_us >= copy.total_budget_us ||
        !copy.max_call_us || copy.max_call_us > P4_BOARD_UPDATE_MAX_CALL_US ||
        copy.gates.manifest_accepted != 1u || copy.gates.inspection_passed != 1u ||
        copy.gates.recovery_verified != 1u || copy.gates.target_compatible != 1u ||
        !wifi_ota_span_valid(base, runtime, copy.image, copy.image_size) ||
        !wifi_ota_spans_disjoint(copy.image, copy.image_size, request, sizeof(*request)) ||
        !wifi_ota_spans_disjoint(copy.image, copy.image_size, &wifi_ota_queue,
                               sizeof(wifi_ota_queue))) goto done;
    if (!AttemptSemaphore(&wifi_ota_queue.lock)) goto done;
    if (wifi_ota_queue.state != P4_WIFI_OTA_JOB_INVALID) {
        ReleaseSemaphore(&wifi_ota_queue.lock);
        goto done;
    }
    ReleaseSemaphore(&wifi_ota_queue.lock);
    /* client_lock excludes competing submit/owner retirement; bytes are copied
     * before the maintenance clock or quiescence begins. No queue lock is held
     * across allocation/copy or the recursive requester helper. */
    image = AllocVec(copy.image_size, MEMF_PUBLIC);
    if (!image) goto done;
    CopyMem(copy.image, image, copy.image_size);
    token = wifi_maintenance_request(base);
    if (!token) goto done;
    ObtainSemaphore(&wifi_ota_queue.lock);
    wifi_ota_queue.base = base;
    wifi_ota_queue.requester = FindTask(NULL);
    wifi_ota_queue.request = copy;
    wifi_ota_queue.request.image = image;
    wifi_ota_queue.image = image;
    wifi_ota_queue.token = token;
    wifi_ota_queue.generation = runtime->context->generation;
    wifi_ota_queue.acknowledged_bytes = 0;
    __atomic_store_n(&wifi_ota_queue.cancelled, 0u, __ATOMIC_RELEASE);
    wifi_ota_queue.engine_returned = 0;
    {
        const void *objects[] = {base, runtime, runtime->context, runtime->owner,
            runtime->control, runtime->fifo, runtime->context->host, runtime->tx,
            runtime->init, base->callbacks};
        const size_t sizes[] = {sizeof(*base), sizeof(*runtime), sizeof(*runtime->context),
            sizeof(*runtime->owner), sizeof(*runtime->control), sizeof(*runtime->fifo),
            sizeof(*runtime->context->host), sizeof(*runtime->tx), sizeof(*runtime->init),
            sizeof(*base->callbacks)};
        unsigned i;
        for (i = 0; i < sizeof(objects) / sizeof(objects[0]); ++i) {
            wifi_ota_queue.excluded_start[i] = (uintptr_t)objects[i];
            wifi_ota_queue.excluded_size[i] = objects[i] ? sizes[i] : 0;
        }
    }
    p4host_zero(&wifi_ota_queue.working_result, sizeof(wifi_ota_queue.working_result));
    wifi_ota_queue.state = P4_WIFI_OTA_JOB_QUEUED;
    ReleaseSemaphore(&wifi_ota_queue.lock);
    image = NULL; /* Ownership committed with token/state under queue lock. */
done:
    if (image) FreeVec(image);
    ReleaseSemaphore(&base->client_lock);
    return token;
}

/* No client_lock: these metadata operations remain usable during the owner
 * engine run. Requester identity is compared, never dereferenced or signalled. */
static int wifi_ota_queue_requester(struct P4WifiBase *base, uint32_t token)
{
    return base && base == wifi_resource_base && base == wifi_ota_queue.base &&
        token && token == wifi_ota_queue.token &&
        wifi_ota_queue.requester == FindTask(NULL) &&
        wifi_ota_queue.state != P4_WIFI_OTA_JOB_INVALID;
}

enum p4_wifi_ota_job_state p4_wifi_ota_poll(struct P4WifiBase *base,
    uint32_t token, struct p4_wifi_ota_observation *output)
{
    enum p4_wifi_ota_job_state state = P4_WIFI_OTA_JOB_INVALID;
    struct p4_wifi_ota_observation snapshot;
    unsigned i;
    if (!base || base != wifi_resource_base || !output || !token ||
        (uintptr_t)output % __alignof__(*output) ||
        !wifi_ota_spans_disjoint(output, sizeof(*output), base, sizeof(*base)) ||
        !wifi_ota_spans_disjoint(output, sizeof(*output), &wifi_ota_queue,
                               sizeof(wifi_ota_queue)) ||
        !wifi_ota_spans_disjoint(output, sizeof(*output), &snapshot, sizeof(snapshot)))
        return state;
    if (!AttemptSemaphore(&wifi_ota_queue.lock)) return P4_WIFI_OTA_JOB_BUSY;
    for (i = 0; i < sizeof(wifi_ota_queue.excluded_start) /
                    sizeof(wifi_ota_queue.excluded_start[0]); ++i)
        if (wifi_ota_queue.excluded_size[i] &&
            !wifi_ota_spans_disjoint(output, sizeof(*output),
                (const void *)wifi_ota_queue.excluded_start[i], wifi_ota_queue.excluded_size[i])) {
            ReleaseSemaphore(&wifi_ota_queue.lock);
            return state;
        }
    if (wifi_ota_queue_requester(base, token) &&
        (!wifi_ota_queue.image || wifi_ota_spans_disjoint(output, sizeof(*output),
            wifi_ota_queue.image, wifi_ota_queue.request.image_size))) {
        p4host_zero(&snapshot, sizeof(snapshot));
        snapshot.token = token;
        snapshot.generation = wifi_ota_queue.generation;
        snapshot.state = state = wifi_ota_queue.state;
        snapshot.acknowledged_bytes = wifi_ota_queue.acknowledged_bytes;
        snapshot.cancel_requested = !!__atomic_load_n(&wifi_ota_queue.cancelled, __ATOMIC_ACQUIRE);
        if (state == P4_WIFI_OTA_JOB_DONE) {
            snapshot.result_valid = 1u;
            snapshot.result = wifi_ota_queue.working_result;
        }
        CopyMem(&snapshot, output, sizeof(snapshot));
    }
    ReleaseSemaphore(&wifi_ota_queue.lock);
    return state;
}

int p4_wifi_ota_cancel(struct P4WifiBase *base, uint32_t token)
{
    int accepted = 0;
    if (!base || base != wifi_resource_base || !token ||
        !AttemptSemaphore(&wifi_ota_queue.lock)) return 0;
    if (wifi_ota_queue_requester(base, token)) {
        if (wifi_ota_queue.state != P4_WIFI_OTA_JOB_DONE)
            __atomic_store_n(&wifi_ota_queue.cancelled, 1u, __ATOMIC_RELEASE);
        accepted = 1;
    }
    ReleaseSemaphore(&wifi_ota_queue.lock);
    return accepted;
}

int p4_wifi_ota_discard(struct P4WifiBase *base, uint32_t token)
{
    int accepted = 0;
    if (!base || base != wifi_resource_base || !token ||
        !AttemptSemaphore(&wifi_ota_queue.lock)) return 0;
    if (wifi_ota_queue_requester(base, token) &&
        wifi_ota_queue.state == P4_WIFI_OTA_JOB_DONE && !wifi_ota_queue.image) {
        wifi_ota_queue.requester = NULL;
        wifi_ota_queue.base = NULL;
        wifi_ota_queue.token = wifi_ota_queue.generation = 0;
        wifi_ota_queue.acknowledged_bytes = 0;
        __atomic_store_n(&wifi_ota_queue.cancelled, 0u, __ATOMIC_RELEASE);
        p4host_zero(&wifi_ota_queue.request, sizeof(wifi_ota_queue.request));
        p4host_zero(&wifi_ota_queue.working_result, sizeof(wifi_ota_queue.working_result));
        p4host_zero(wifi_ota_queue.excluded_start, sizeof(wifi_ota_queue.excluded_start));
        p4host_zero(wifi_ota_queue.excluded_size, sizeof(wifi_ota_queue.excluded_size));
        wifi_ota_queue.state = P4_WIFI_OTA_JOB_INVALID;
        accepted = 1;
    }
    ReleaseSemaphore(&wifi_ota_queue.lock);
    return accepted;
}

static int wifi_ota_queue_source(void *opaque)
{
    struct wifi_ota_source_context *source = opaque;
    struct wifi_ota_native_queue *queue = source->queue;
    /* Only owner changes these fields during RUNNING; submit/discard cannot
     * mutate them. A concurrent metadata poll must not abort a valid source. */
    return queue == &wifi_ota_queue && queue->state == P4_WIFI_OTA_JOB_RUNNING &&
        queue->image && queue->image == queue->request.image;
}

static int wifi_ota_queue_cancelled(void *opaque)
{
    struct wifi_ota_source_context *source = opaque;
    struct wifi_ota_native_queue *queue = source->queue;
    struct wifi_device_runtime *runtime;
    int cancelled;
    if (queue != &wifi_ota_queue) return 1;
    cancelled = !!__atomic_load_n(&queue->cancelled, __ATOMIC_ACQUIRE);
    /* Cancellation is an atomic query, not blocked by poll or publication.
     * Progress publication is best-effort; DONE always carries exact counts. */
    if (!AttemptSemaphore(&queue->lock)) return cancelled;
    if (queue->state == P4_WIFI_OTA_JOB_RUNNING) {
        /* This callback runs only inside owner/client_lock. Publish native
         * acknowledged-byte accounting, never the live engine result. */
        runtime = queue->base->runtime;
        if (runtime) queue->acknowledged_bytes = runtime->control->ota_acknowledged_bytes;
    }
    ReleaseSemaphore(&queue->lock);
    return cancelled;
}

/* client_lock and queue lock held in owner; this consumes/releases queue lock.
 * Retain terminal data independently of runtime;
 * clear source ownership before freeing exactly once outside queue lock. */
static void wifi_ota_queue_publish(void)
{
    uint8_t *image = wifi_ota_queue.image;
    wifi_ota_queue.acknowledged_bytes = wifi_ota_queue.working_result.acknowledged_bytes;
    wifi_ota_queue.image = NULL;
    wifi_ota_queue.request.image = NULL;
    wifi_ota_queue.state = P4_WIFI_OTA_JOB_DONE;
    ReleaseSemaphore(&wifi_ota_queue.lock);
    if (image) FreeVec(image);
}

/* Called before normal maintenance handling. A queued cancellation may cancel
 * REQUESTED without Stop; ACTIVE cancellation goes through the actual engine.
 * Returning0 means no queue handling,1 means keep this owner iteration fenced. */
static int wifi_ota_queue_service(struct P4WifiBase *base,
    struct wifi_device_runtime *runtime)
{
    struct p4_wifi_owner_ota_job job;
    struct wifi_ota_source_context source;
    if (!AttemptSemaphore(&wifi_ota_queue.lock)) return 0;
    if (wifi_ota_queue.base != base ||
        wifi_ota_queue.state == P4_WIFI_OTA_JOB_INVALID ||
        wifi_ota_queue.state == P4_WIFI_OTA_JOB_DONE) {
        ReleaseSemaphore(&wifi_ota_queue.lock);
        return 0;
    }
    if (wifi_ota_queue.state == P4_WIFI_OTA_JOB_RUNNING) {
        if (wifi_ota_queue.engine_returned) wifi_ota_queue_publish();
        else ReleaseSemaphore(&wifi_ota_queue.lock);
        return 1;
    }
    if (wifi_ota_queue.token != base->maintenance_token ||
        wifi_ota_queue.requester != base->maintenance_task ||
        wifi_ota_queue.generation != runtime->context->generation ||
        !wifi_discovery_session_valid(base, runtime) ||
        (base->maintenance_state != P4_WIFI_MAINT_REQUESTED &&
         base->maintenance_state != P4_WIFI_MAINT_ACTIVE)) {
        wifi_ota_queue.working_result.status = P4_BOARD_UPDATE_LEASE_FAILED;
        wifi_ota_queue_publish();
        return 0;
    }
    if (__atomic_load_n(&wifi_ota_queue.cancelled, __ATOMIC_ACQUIRE) &&
        base->maintenance_state == P4_WIFI_MAINT_REQUESTED) {
        wifi_ota_queue.working_result.status = P4_BOARD_UPDATE_CANCELLED_BEFORE_BEGIN;
        wifi_ota_queue.working_result.finish_mode = P4_BOARD_UPDATE_FINISH_NO_BEGIN;
        base->maintenance_state = P4_WIFI_MAINT_RELEASED;
        wifi_ota_queue_publish();
        return 1;
    }
    if (base->maintenance_state != P4_WIFI_MAINT_ACTIVE) {
        ReleaseSemaphore(&wifi_ota_queue.lock);
        return 0;
    }
    p4host_zero(&job, sizeof(job));
    job.image = wifi_ota_queue.image;
    job.image_size = wifi_ota_queue.request.image_size;
    job.total_budget_us = wifi_ota_queue.request.total_budget_us;
    job.finish_reserve_us = wifi_ota_queue.request.finish_reserve_us;
    job.max_call_us = wifi_ota_queue.request.max_call_us;
    job.gates = wifi_ota_queue.request.gates;
    source.queue = &wifi_ota_queue;
    job.source_context = &source;
    job.source_context_size = sizeof(source);
    job.source_held = wifi_ota_queue_source;
    job.cancelled = wifi_ota_queue_cancelled;
    wifi_ota_queue.state = P4_WIFI_OTA_JOB_RUNNING;
    ReleaseSemaphore(&wifi_ota_queue.lock);
    wifi_ota_queue.working_result.status = p4_wifi_owner_ota_run(base,
        wifi_ota_queue.token, wifi_ota_queue.generation, &job,
        &wifi_ota_queue.working_result);
    /* Atomic engine admission refusal leaves result otherwise untouched and
     * owns no finalization. Retire the already-requested lease, not a replay. */
    if (wifi_ota_queue.working_result.status == P4_BOARD_UPDATE_INVALID_INPUT) {
        base->maintenance_state = P4_WIFI_MAINT_FAILED;
        base->associated = FALSE;
    }
    wifi_ota_queue.engine_returned = 1u;
    if (AttemptSemaphore(&wifi_ota_queue.lock)) wifi_ota_queue_publish();
    return 1;
}

static void wifi_ota_queue_retire(struct P4WifiBase *base)
{
    /* Teardown metadata only, after any synchronous engine has returned. */
    ObtainSemaphore(&wifi_ota_queue.lock);
    if (wifi_ota_queue.base == base &&
        (wifi_ota_queue.state == P4_WIFI_OTA_JOB_QUEUED ||
         wifi_ota_queue.state == P4_WIFI_OTA_JOB_RUNNING)) {
        if (!wifi_ota_queue.engine_returned)
            wifi_ota_queue.working_result.status = P4_BOARD_UPDATE_LEASE_FAILED;
        wifi_ota_queue_publish();
    } else ReleaseSemaphore(&wifi_ota_queue.lock);
}

static BOOL wifi_maintenance_fence(struct P4WifiBase *base, ULONG token,
                                    ULONG mode)
{
    struct wifi_device_runtime *runtime;
    BOOL accepted = FALSE;
    if (!base || !token || mode < P4_WIFI_MAINT_FENCE_INCOMPLETE ||
        mode > P4_WIFI_MAINT_FENCE_WAIT_REBOOT ||
        !AttemptSemaphore(&base->client_lock)) return FALSE;
    runtime = base->runtime;
    /* A future owner OTA job must arm before BEGIN. Its requester may then
     * confirm that exact disposition, never replace it with a weaker one.
     * FENCING still requires owner confirmation before it becomes FENCED. */
    if (base->maintenance_token == token &&
        base->maintenance_task == FindTask(NULL) &&
        base->owner_task != FindTask(NULL) &&
        base->maintenance_state == P4_WIFI_MAINT_ACTIVE &&
        (!base->maintenance_fence_mode ||
         base->maintenance_fence_mode == mode) &&
        wifi_discovery_session_valid(base, runtime) &&
        wifi_owner_remaining(runtime->context, base->maintenance_started,
                              P4_WIFI_MAINT_LEASE_US) &&
        runtime->control->discovery_state != P4_WIFI_DISCOVERY_REQUESTED &&
        !runtime->owner->pending_active && !runtime->owner->partial_active &&
        !runtime->owner->ids.active_uid && !runtime->fifo->busy) {
        base->maintenance_fence_mode = mode;
        base->maintenance_state = P4_WIFI_MAINT_FENCING;
        base->associated = FALSE;
        wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
        accepted = TRUE;
    }
    ReleaseSemaphore(&base->client_lock);
    return accepted;
}

/* Owner-only, with client_lock held and no SDMMC ownership on entry. Return0
 * retires session,1 permits client service,2 keeps maintenance fenced. Only
 * the private owned queue can dispatch OTA here; normal polling stays barred. */
static int wifi_maintenance_service(struct P4WifiBase *base,
    struct wifi_device_runtime *runtime)
{
    struct wifi_probe_context *context = runtime->context;
    ULONG remaining, wait;
    BOOL fenced;
    if (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
        base->maintenance_state != P4_WIFI_MAINT_RELEASED)
        context->first_join_pending = FALSE;
    if (wifi_ota_queue_service(base, runtime)) return 2;
    if (base->maintenance_state == P4_WIFI_MAINT_FENCED)
        return 2; /* Silent until an explicitly coordinated recovery. */
    if (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
        base->maintenance_state == P4_WIFI_MAINT_RELEASED) return 1;
    remaining = wifi_owner_remaining(context, base->maintenance_started,
                                     P4_WIFI_MAINT_LEASE_US);
    if (!remaining || runtime->owner->poisoned || runtime->fifo->poisoned ||
        runtime->owner->generation != context->generation ||
        runtime->fifo->generation != context->generation) goto failed;
    if (base->maintenance_state == P4_WIFI_MAINT_FENCING) {
        if (base->owner_task != FindTask(NULL) ||
            base->client_lock.ss_Owner != FindTask(NULL) ||
            context->host->lock.ss_Owner == FindTask(NULL) ||
            !base->maintenance_fence_mode ||
            runtime->owner->pending_active || runtime->owner->partial_active ||
            runtime->owner->ids.active_uid || runtime->fifo->busy) goto failed;
        wait = remaining < P4_HOSTED_OWNER_MAX_ACQUIRE_US
            ? remaining : P4_HOSTED_OWNER_MAX_ACQUIRE_US;
        if (!wifi_owner_acquire(context, wait)) goto failed;
        fenced = wifi_tx_session(context, context->generation) &&
            wifi_discovery_session_valid(base, runtime) &&
            wifi_owner_remaining(context, base->maintenance_started,
                                  P4_WIFI_MAINT_LEASE_US) &&
            !wifi_owner_stopping(context);
        if (fenced) {
            base->ready = FALSE;
            base->associated = FALSE;
            base->maintenance_state = P4_WIFI_MAINT_FENCED;
        }
        wifi_owner_release(context);
        if (!fenced) goto failed;
        return 2;
    }
    if (base->maintenance_state == P4_WIFI_MAINT_REQUESTED) {
        if (runtime->owner->pending_active || runtime->owner->ids.active_uid ||
            runtime->owner->partial_active || runtime->fifo->busy) return 2;
        base->associated = FALSE;
        base->link_state = P4_WIFI_LINK_UNKNOWN;
        p4host_zero(&base->confirmed_ap, sizeof(base->confirmed_ap));
        p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
        if (base->client && base->callbacks)
            base->callbacks->stopped(base->client);
        wifi_hci_stopped(base);
        if (remaining > 8000000UL) remaining = 8000000UL;
        if (!wifi_owner_request(context, runtime->owner, runtime->control,
            runtime->fifo, runtime->checksum, 281u, remaining)) goto failed;
        if (!wifi_owner_remaining(context, base->maintenance_started,
                                  P4_WIFI_MAINT_LEASE_US)) goto failed;
        base->maintenance_state = P4_WIFI_MAINT_ACTIVE;
        return 2;
    }
    if (base->maintenance_state == P4_WIFI_MAINT_ACTIVE) {
        /* Future OTA dispatch arms before BEGIN while keeping ACTIVE for its
         * private transport. Never service discovery after that obligation;
         * a queued query cannot outlive the no-normal-traffic boundary. */
        if (base->maintenance_fence_mode) {
            wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
            return 2;
        }
        if (!wifi_maintenance_discovery_service(base, runtime)) goto failed;
        return 2;
    }
    if (base->maintenance_state == P4_WIFI_MAINT_RELEASING) {
        if (remaining > 8000000UL) remaining = 8000000UL;
        if (!wifi_owner_request(context, runtime->owner, runtime->control,
            runtime->fifo, runtime->checksum, 280u, remaining)) goto failed;
        if (!wifi_owner_remaining(context, base->maintenance_started,
                                  P4_WIFI_MAINT_LEASE_US)) goto failed;
        base->maintenance_state = P4_WIFI_MAINT_RELEASED;
        if (base->client && base->callbacks)
            base->callbacks->ready(base->client, base->mac);
        wifi_hci_ready(base);
        return 1;
    }
failed:
    base->maintenance_state = P4_WIFI_MAINT_FAILED;
    base->associated = FALSE;
    wifi_maintenance_discovery_clear(runtime, P4_WIFI_DISCOVERY_FAILED);
    return 0;
}

/* Enter with the bootstrap acquisition held, and always return unowned.
 * Preserved OPEN has already populated owner.rx before config buffer reuse.
 * State/buffers/control were allocated before acquiring the host. */
static void wifi_owner_service(struct wifi_probe_context *context,
    struct p4_hosted_owner *owner, struct wifi_owner_control *control,
    struct p4_hosted_open_result *opened,
    const struct p4_hosted_open_ops *open_ops,
    const struct p4_hosted_tx_ops *tx_ops,
    p4_sdio_setup_ops_t *setup_ops, p4_sdio_setup_result_t *setup,
    p4_sdio_restore_result_t *restored)
{
#if P4_WIFI_GUITION_BGN_PROFILE
    static const uint32_t startup_ids[] = {278u, 260u, 280u, 297u, 298u, 257u};
#else
    static const uint32_t startup_ids[] = {278u, 260u, 280u, 257u};
#endif
    struct P4SDMMCHost *host = context->host;
    ULONG clock_hz = host->slot_clock[P4_BOARD_WIFI_SLOT];
    unsigned checksum = !!(opened->init.capabilities & P4_HOSTED_CONFIG_CAP_CHECKSUM);
    unsigned index;
    ULONG cleanup_start, cleanup_remaining, cleanup_wait;
    int protocol_cleanup = 1;
    const char *exit_phase = "startup";
    struct P4WifiBase *base = wifi_resource_base;
    struct wifi_device_runtime runtime;
    BOOL fresh_reset = context->reset_fresh;
    context->reset_fresh = FALSE;
    context->first_join_pending = FALSE;
    context->first_join_revision = 0;
    /* Only a fresh C6 reset proves that no CONNECT of ours is active. */
    context->peer_connect_outstanding = fresh_reset != TRUE;
    runtime.context = context;
    runtime.owner = owner;
    runtime.control = control;
    runtime.fifo = &opened->fifo_state;
    runtime.tx = tx_ops;
    runtime.checksum = checksum;
    runtime.servicing = FALSE;
    runtime.scanning = FALSE;
    runtime.init = &opened->init;
    control->rx_ops.context = context;
    control->rx_ops.session_ok = wifi_tx_session;
    control->rx_ops.budget_ok = wifi_budget;
    control->rx_ops.read_word = wifi_word_read;
    control->rx_ops.write_word = wifi_word_write;
    control->rx_ops.read_fifo = wifi_fifo_read;
    control->rx_ops.read_status_length = wifi_read_status_length;
    control->ops.context = context;
    control->ops.acquire = wifi_owner_acquire;
    control->ops.set_budget = wifi_owner_budget;
    control->ops.release = wifi_owner_release;
    control->ops.now_us = wifi_owner_now;
    control->ops.wait = wifi_owner_wait;
    control->ops.stopping = wifi_owner_stopping;
    control->ops.dispatch_event = wifi_owner_event;
    control->ops.dispatch_frame = wifi_owner_frame;
    control->ops.dispatch_hci = wifi_owner_hci;
    control->ops.rx = &control->rx_ops;
    control->ops.tx = tx_ops;
    /* Budget the largest FIFO read conservatively at one bit per clock,
     * plus time for the register and DMA setup commands. */
    control->ops.minimum_slice_us = clock_hz ?
        (uint32_t)(((uint64_t)sizeof(owner->wire) * 8000000u + clock_hz - 1u) /
                   clock_hz) + 20000u : P4_HOSTED_OWNER_MAX_SLICE_US;
    wifi_owner_release(context);
#if P4_WIFI_SDIO_DATA_CLOCK_HZ
    bug("[WiFi] SDIO data clock=%lu Hz width=%u\n",
        clock_hz, P4_WIFI_SDIO_4BIT_TEST ? 4u : 1u);
#endif
    context->owner_started = FALSE;
    context->owner_init_seen = FALSE;
    context->accepted_profile = 0;
    context->accepted_generation = 0;
    context->accepted_revision = 0;
    p4host_zero(&context->accepted_ap, sizeof(context->accepted_ap));
    if (p4_hosted_link_init(&context->link_observation, context->generation) &&
        p4_hosted_owner_ids_init(owner, context->generation,
                                context->owner_open_start)) {
        for (index = 0; index < sizeof(startup_ids) / sizeof(startup_ids[0]); ++index)
            if (!wifi_owner_request(context, owner, control, &opened->fifo_state,
                checksum, startup_ids[index], wifi_owner_remaining(context,
                    context->owner_boot_start, 8000000UL)))
                break;
        control->startup_ok = index == sizeof(startup_ids) / sizeof(startup_ids[0]);
#if P4_WIFI_GUITION_BGN_PROFILE
        if (control->startup_ok)
            control->startup_ok = p4_hosted_wifi_bgn_profile_confirmed(
                control->wifi_protocol.status,
                control->wifi_protocol.protocol_bitmap);
#endif
        if (control->startup_ok) {
            context->owner_started = TRUE;
            wifi_owner_initial_join_start(context, fresh_reset);
            if (wifi_waiter_open(&context->waiter)) {
#if P4_WIFI_SDIO_DATA_CLOCK_HZ
                context->dat1_bit = AllocSignal(-1);
                if (context->dat1_bit >= 0) {
                    ULONG mask = 1UL << context->dat1_bit;
                    if (p4_wifi_dat1_open(&context->dat1, FindTask(NULL), mask))
                        context->dat1_mask = mask;
                    else
                        FreeSignal(context->dat1_bit);
                }
#if P4_WIFI_ASSOC_DIAGNOSTICS
                bug("[WiFiSDIO] DAT1 wake enabled=%u reason=%lu detail=%lu\n",
                    !!context->dat1_mask, context->dat1.error, context->dat1.error_detail);
#endif
#endif
                ObtainSemaphore(&wifi_work_lock);
                wifi_work_context = context;
                wifi_work_task = FindTask(NULL);
                ReleaseSemaphore(&wifi_work_lock);
            }
            ObtainSemaphore(&base->client_lock);
            CopyMem(control->mac.mac, base->mac, sizeof(base->mac));
            base->owner_task = FindTask(NULL);
            base->runtime = &runtime;
            base->ready = TRUE;
            if (base->client && base->callbacks)
                base->callbacks->ready(base->client, base->mac);
            wifi_hci_ready(base);
            ReleaseSemaphore(&base->client_lock);
            /* Identity/status only. No SSID, passwords or peer payload logs. */
            bug("[WiFi] owner ready CPU=%u MAC=%02x:%02x:%02x:%02x:%02x:%02x\n",
                P4_WIFI_OWNER_CPU, control->mac.mac[0], control->mac.mac[1],
                control->mac.mac[2], control->mac.mac[3], control->mac.mac[4],
                control->mac.mac[5]);
            exit_phase = "stop-request";
            while (!wifi_owner_stopping(context)) {
                int maintenance;
                BOOL poll_transport, data_active;
                ObtainSemaphore(&base->client_lock);
                maintenance = wifi_maintenance_service(base, &runtime);
                if (maintenance == 1 && base->client && base->callbacks) {
#if P4_WIFI_ASSOC_DIAGNOSTICS
                    wifi_work_observed(context);
#endif
                    runtime.servicing = TRUE;
                    base->callbacks->service(base->client, base);
                    runtime.servicing = FALSE;
                }
                if (maintenance == 1)
                    wifi_owner_bt_service(base, &runtime);
                if (maintenance == 1 && base->hci_client &&
                    base->hci_callbacks) {
                    runtime.servicing = TRUE;
                    base->hci_callbacks->service(base->hci_client, base);
                    runtime.servicing = FALSE;
                }
                /* Pending fragmented RX must drain before Stop admission.
                 * ACTIVE never enters the normal FIFO poll path: future
                 * maintenance RPC jobs must run here in this same owner. */
                poll_transport = wifi_maintenance_normal_poll(base->maintenance_state);
                ReleaseSemaphore(&base->client_lock);
                if (!maintenance) {
                    exit_phase = "maintenance";
                    break;
                }
                if (poll_transport && !p4_hosted_owner_step(owner, &opened->fifo_state, &control->ops,
                    context->generation, checksum, P4_HOSTED_OWNER_MAX_SLICE_US,
                    &control->result)) {
                    exit_phase = "poll";
                    break;
                }
                ObtainSemaphore(&base->client_lock);
                if ((base->maintenance_state == P4_WIFI_MAINT_IDLE ||
                     base->maintenance_state == P4_WIFI_MAINT_RELEASED) &&
                    !wifi_owner_refresh_link_snapshot(context, owner, control,
                        &opened->fifo_state, checksum)) maintenance = 0;
                data_active = base->associated &&
                    (base->maintenance_state == P4_WIFI_MAINT_IDLE ||
                     base->maintenance_state == P4_WIFI_MAINT_RELEASED);
                ReleaseSemaphore(&base->client_lock);
                if (!maintenance) {
                    exit_phase = "link-refresh";
                    break;
                }
#if P4_WIFI_ASSOC_DIAGNOSTICS
                if (data_active && (ULONG)(host->now_us() - context->report_started) >= 5000000UL) {
                    context->report_started = host->now_us();
                    bug("[WiFiSDIO] dat1=%lu isr=%lu work=%lu timer=%lu queued=%lu avg_queue_us=%lu max_queue_us=%lu fifo_r=%lu fifo_w=%lu avg_fifo_us=%lu max_fifo_us=%lu reg_ops=%lu avg_reg_us=%lu tokens=%lu dat1_fifo_us=%lu dat1_samples=%lu throttle=%lu/%lu\n",
                        context->dat1_wakes, __atomic_load_n(&context->dat1.irq_count, __ATOMIC_RELAXED),
                        context->work_wakes, context->timed_wakes,
                        wifi_queue_samples, wifi_queue_us / (wifi_queue_samples ? wifi_queue_samples : 1),
                        wifi_queue_max, context->fifo_reads, context->fifo_writes,
                        context->fifo_reads || context->fifo_writes ?
                            context->fifo_us / (context->fifo_reads + context->fifo_writes) : 0,
                        context->fifo_max_us, context->reg_ops,
                        context->reg_ops ? context->reg_us / context->reg_ops : 0,
                        context->tokens, context->dat1_samples ? context->dat1_to_fifo_us / context->dat1_samples : 0,
                        context->dat1_samples, (ULONG)owner->rx.start_throttle_count,
                        (ULONG)owner->rx.stop_throttle_count);
                    struct wifi_tx_intervals q;
                    const ULONG *f = context->fifo_intervals.bins;
                    ObtainSemaphore(&wifi_work_lock);
                    q = context->queue_intervals;
                    ReleaseSemaphore(&wifi_work_lock);
                    bug("[WiFiTXGap] queue=%lu/%lu/%lu/%lu fifo=%lu/%lu/%lu/%lu\n",
                        q.bins[0], q.bins[1], q.bins[2], q.bins[3],
                        f[0], f[1], f[2], f[3]);
                    wifi_queue_us = wifi_queue_samples = wifi_queue_max = 0;
                    context->dat1_to_fifo_us = context->dat1_samples = 0;
                    context->reg_ops = context->reg_us = context->tokens = 0;
                    context->fifo_reads = context->fifo_writes = context->fifo_us = context->fifo_max_us = 0;
                }
#endif
                wifi_runtime_wait(context, data_active);
            }
        }
    }
    /* Stop/deinit RPCs below reuse control->result and can dispatch events. */
    bug("[WiFi] owner exit phase=%s owner_poisoned=%u fifo_poisoned=%u "
        "last_op_error=%u rx_error=%u events=%u last=%u\n",
        exit_phase, owner->poisoned, opened->fifo_state.poisoned,
        (unsigned)control->result.error, (unsigned)control->result.rx_error,
        context->owner_events, context->owner_last_event);
    ObtainSemaphore(&base->client_lock);
    base->ready = FALSE;
    wifi_ota_queue_retire(base);
    wifi_maintenance_discovery_clear(base->runtime, P4_WIFI_DISCOVERY_FAILED);
    if (base->maintenance_state != P4_WIFI_MAINT_IDLE &&
        base->maintenance_state != P4_WIFI_MAINT_RELEASED &&
        base->maintenance_state != P4_WIFI_MAINT_FENCED)
        base->maintenance_state = P4_WIFI_MAINT_FAILED;
    base->associated = FALSE;
    base->link_state = P4_WIFI_LINK_UNKNOWN;
    p4host_zero(&base->observed_ap, sizeof(base->observed_ap));
    p4host_zero(&base->confirmed_ap, sizeof(base->confirmed_ap));
    base->runtime = NULL;
    /* A new session starts with a reset coprocessor. */
    base->hci_bt_state = P4_WIFI_BT_OFF;
    context->accepted_profile = 0;
    context->accepted_generation = 0;
    context->accepted_revision = 0;
    p4host_zero(&context->accepted_ap, sizeof(context->accepted_ap));
    base->owner_task = NULL;
    if (base->client && base->callbacks)
        base->callbacks->stopped(base->client);
    wifi_hci_stopped(base);
    ReleaseSemaphore(&base->client_lock);
    ObtainSemaphore(&wifi_work_lock);
    wifi_work_task = NULL;
    wifi_work_context = NULL;
#if P4_WIFI_ASSOC_DIAGNOSTICS
    wifi_queue_pending = FALSE;
#endif
    ReleaseSemaphore(&wifi_work_lock);
    if (context->dat1_mask) {
        p4_wifi_dat1_close(&context->dat1);
        SetSignal(0, context->dat1_mask);
        FreeSignal(context->dat1_bit);
        context->dat1_mask = 0;
    }
    wifi_waiter_close(&context->waiter);
    context->owner_cleanup = TRUE; /* SIGBREAK cannot cancel its own cleanup. */
    cleanup_start = wifi_owner_now(context);
    if (wifi_maintenance_cleanup_allowed(base) &&
        !owner->poisoned && !opened->fifo_state.poisoned) {
        if (control->start_attempted)
            protocol_cleanup = wifi_owner_request(context, owner, control,
                &opened->fifo_state, checksum, 281u,
                wifi_owner_remaining(context, cleanup_start, 2000000UL));
        if (control->init_attempted)
            protocol_cleanup = wifi_owner_request(context, owner, control,
                &opened->fifo_state, checksum, 279u,
                wifi_owner_remaining(context, cleanup_start, 2000000UL)) && protocol_cleanup;
    } else protocol_cleanup = 0;
    /* Failed ordinary cleanup gets one bounded CLOSE/restoration attempt.
     * A sticky terminal fence prohibits even this, never resetting the peer. */
    cleanup_remaining = wifi_owner_remaining(context, cleanup_start, 2000000UL);
    cleanup_wait = cleanup_remaining < P4_HOSTED_OWNER_MAX_ACQUIRE_US
        ? cleanup_remaining : P4_HOSTED_OWNER_MAX_ACQUIRE_US;
    if (wifi_maintenance_cleanup_allowed(base) &&
        cleanup_wait && host->acquire(host, cleanup_wait)) {
        ULONG remaining = wifi_owner_remaining(context, cleanup_start, 2000000UL);
        if (remaining && wifi_tx_session(context, context->generation) &&
            host->set_budget(host, remaining)) {
            opened->fifo_poisoned = opened->fifo_state.poisoned;
            int close_ok = p4_hosted_open_cleanup(open_ops, opened);
            int restore_ok = p4_sdio_restore_function1(setup_ops, setup, restored);
#if P4_WIFI_SDIO_4BIT_TEST
            restore_ok = wifi_restore_one_bit(context) && restore_ok;
#endif
#if P4_WIFI_SDIO_HIGH_SPEED_TEST
            restore_ok = wifi_restore_speed(context) && restore_ok;
#endif
            control->cleanup_ok = protocol_cleanup && close_ok && restore_ok;
        }
        wifi_owner_release(context);
    }
    p4_hosted_owner_cancel(owner, &opened->fifo_state, context->generation);
    p4host_zero(&context->link_snapshot, sizeof(context->link_snapshot));
    context->link_snapshot_matches_hint = FALSE;
    p4host_zero(&control->ap_info, sizeof(control->ap_info));
    bug("[WiFi] owner stopped startup=%u cleanup=%u\n",
        control->startup_ok, control->cleanup_ok);
}
#endif

#if !P4_WIFI_HOSTED_OWNER
static BOOL wifi_device_disconnect(struct P4WifiBase *base)
{
    (void)base;
    return FALSE;
}

static BOOL wifi_device_associate(struct P4WifiBase *base,
    const struct p4_wifi_association_target *target,
    const struct p4_wifi_association_cancel *cancel)
{
    (void)base; (void)target; (void)cancel;
    return FALSE;
}

static BOOL wifi_device_scan(struct P4WifiBase *base,
                             struct p4_wifi_scan_result *output)
{
    (void)base; (void)output;
    return FALSE;
}

static BOOL wifi_device_send(struct P4WifiBase *base,
                             const UBYTE *bytes, ULONG size)
{
    (void)base; (void)bytes; (void)size;
    return FALSE;
}

static BOOL wifi_device_hci_send(struct P4WifiBase *base, UBYTE h4_type,
                                 const UBYTE *body, ULONG length)
{
    (void)base; (void)h4_type; (void)body; (void)length;
    return FALSE;
}
static ULONG wifi_maintenance_request(struct P4WifiBase *base)
{
    (void)base;
    return 0;
}
static ULONG wifi_maintenance_poll(struct P4WifiBase *base, ULONG token)
{
    (void)base; (void)token;
    return P4_WIFI_MAINT_FAILED;
}
static BOOL wifi_maintenance_release(struct P4WifiBase *base, ULONG token)
{
    (void)base; (void)token;
    return FALSE;
}
static BOOL wifi_maintenance_fence(struct P4WifiBase *base, ULONG token, ULONG mode)
{
    (void)base; (void)token; (void)mode;
    return FALSE;
}
static BOOL wifi_maintenance_discover(struct P4WifiBase *base, ULONG token)
{
    (void)base; (void)token;
    return FALSE;
}
static ULONG wifi_maintenance_discovery_poll(struct P4WifiBase *base, ULONG token,
                                             struct p4_wifi_discovery_result *out)
{
    (void)base; (void)token; (void)out;
    return P4_WIFI_DISCOVERY_FAILED;
}
#endif

static void wifi_identify(void)
{
    struct P4SDMMCHost *host = OpenResource(P4_SDMMC_HOST_NAME);
    struct wifi_probe_context context;
#if P4_WIFI_SDIO_RESET_QUERY
    p4_sdio_reset_query_result_t reset_query;
#else
    struct p4_sdio_probe_result result;
#endif
    struct p4_sdio_probe_ops ops;
#if P4_WIFI_SDIO_SETUP
    p4_sdio_setup_ops_t setup_ops;
    p4_sdio_setup_result_t setup;
    p4_sdio_restore_result_t restored;
    int setup_attempted = 0, setup_ok = 0, restore_ok = 0;
#endif
#if P4_WIFI_HOSTED_INIT
    struct p4_hosted_open_ops open_ops;
    struct p4_hosted_open_result opened;
    UBYTE *open_buffer = NULL;
    int open_attempted = 0, open_ok = 0, open_cleanup_ok = 0;
#endif
#if P4_WIFI_HOSTED_REPLY
    struct p4_hosted_tx_ops tx_ops;
    struct p4_hosted_tx_result sent;
    size_t config_size = 0;
    int reply_attempted = 0, reply_ok = 0;
#endif
#if P4_WIFI_HOSTED_OWNER
    struct wifi_owner_storage *owner_storage = NULL;
#endif
#if P4_WIFI_HOSTED_MAC
    struct p4_hosted_startup *wlan = NULL;
    int mac_attempted = 0, mac_ok = 0;
#endif
#if P4_WIFI_HOSTED_SCAN
    struct p4_hosted_scan_sequence *scan = NULL;
    int scan_attempted = 0, scan_ok = 0;
#endif
    struct P4HostCommandResult identify_last;
    ULONG actual = 0, peer_clock, generation;
    ULONG before[WIFI_SNAPSHOT_WORDS], after[WIFI_SNAPSHOT_WORDS];
    unsigned snapshot_index;
    int success = 0;
#if P4_WIFI_HOSTED_INIT
    int data_clock_ok = 1;
#endif
#if P4_WIFI_SDIO_4BIT_TEST
    int width_ok = 0;
#endif
    p4host_zero(&context, sizeof(context));
    p4host_zero(&ops, sizeof(ops));
#if P4_WIFI_SDIO_SETUP
    p4host_zero(&setup_ops, sizeof(setup_ops));
    p4host_zero(&setup, sizeof(setup));
    p4host_zero(&restored, sizeof(restored));
#endif
#if P4_WIFI_HOSTED_INIT
    p4host_zero(&open_ops, sizeof(open_ops));
    p4host_zero(&opened, sizeof(opened));
#endif
#if P4_WIFI_HOSTED_REPLY
    p4host_zero(&tx_ops, sizeof(tx_ops));
    p4host_zero(&sent, sizeof(sent));
#endif
    if (!host || host->abi != P4_SDMMC_HOST_ABI || host->size != sizeof(*host) ||
        !host->acquire || !host->release || !host->set_budget ||
        !host->set_clock || !host->command || !host->now_us)
    {
        bug("[WiFi] compatible shared host absent\n");
        return;
    }
#if P4_BOARD_WIFI_RESET_GPIO >= 0
    /* Only this initial owner startup resets the C6. No shared SDMMC claim
     * is held across the pulse or scheduling delays. Runtime association,
     * cancellation and OTA paths must not silently reset the peer. */
    {
        const struct p4_radio_reset_ops radio_ops = {
            NULL, wifi_radio_read, wifi_radio_write, wifi_radio_wait
        };
        int reset_ok = p4_radio_reset(&radio_ops, P4_BOARD_WIFI_RESET_GPIO,
                                      P4_BOARD_WIFI_RESET_ACTIVE_LEVEL);
        bug("[WiFi] C6 hardware reset gpio=%ld active=%ld pulse_us=200000 settle_us=1000000 ok=%ld\n",
            (LONG)P4_BOARD_WIFI_RESET_GPIO,
            (LONG)P4_BOARD_WIFI_RESET_ACTIVE_LEVEL, (LONG)reset_ok);
        if (!reset_ok)
            return;
#if P4_WIFI_HOSTED_OWNER
        context.reset_fresh = TRUE;
#endif
    }
#endif
#if P4_WIFI_HOSTED_INIT
    /* Allocate outside shared-controller ownership; never put the receive
     * stream on the small process stack or point DMA at that stack. */
    open_buffer = AllocVec(4096, MEMF_PUBLIC | MEMF_CLEAR);
    if (!open_buffer)
    {
        bug("[WiFi] INIT buffer unavailable\n");
        return;
    }
#if P4_WIFI_HOSTED_OWNER
    owner_storage = AllocVec(sizeof(*owner_storage), MEMF_PUBLIC | MEMF_CLEAR);
    if (!owner_storage) {
        FreeVec(open_buffer);
        bug("[WiFi] owner metadata unavailable\n");
        return;
    }
#endif
#if P4_WIFI_HOSTED_MAC
    wlan = AllocVec(sizeof(*wlan), MEMF_PUBLIC | MEMF_CLEAR);
    if (!wlan)
    {
        FreeVec(open_buffer);
        bug("[WiFi] WLAN metadata unavailable\n");
        return;
    }
#if P4_WIFI_HOSTED_SCAN
    scan = AllocVec(sizeof(*scan), MEMF_PUBLIC | MEMF_CLEAR);
    if (!scan)
    {
        FreeVec(wlan);
        FreeVec(open_buffer);
        bug("[WiFi] scan metadata unavailable\n");
        return;
    }
#endif
#endif
#endif
    if (!host->acquire(host, P4_SDMMC_HOST_WAIT_US))
    {
#if P4_WIFI_HOSTED_INIT
        FreeVec(open_buffer);
#if P4_WIFI_HOSTED_MAC
        FreeVec(wlan);
#if P4_WIFI_HOSTED_SCAN
        FreeVec(scan);
#endif
#endif
#endif
        bug("[WiFi] shared host busy\n");
#if P4_WIFI_HOSTED_OWNER
        FreeVec(owner_storage);
#endif
        return;
    }
    peer_clock = host->slot_clock[0];
    generation = host->generation;
    /* No reset of a healthy peer, and no silent reset of a faulted host.
     * Storage owns initialization/recovery; radio joins only healthy state. */
    if (!host->initialization_started || !peer_clock || !host->host_div ||
        host->host_div > 16 || host->dma_faulted || host->dma_length ||
        !host->set_budget(host,
#if P4_WIFI_SDIO_SETUP
                          8000000UL /* Reserve a distinct2s cleanup phase. */
#else
                          P4_SDMMC_BUDGET_MAX_US
#endif
                          ))
    {
        host->release(host);
#if P4_WIFI_HOSTED_INIT
        FreeVec(open_buffer);
#if P4_WIFI_HOSTED_MAC
        FreeVec(wlan);
#if P4_WIFI_HOSTED_SCAN
        FreeVec(scan);
#endif
#endif
#endif
        bug("[WiFi] host not ready for bounded join\n");
#if P4_WIFI_HOSTED_OWNER
        FreeVec(owner_storage);
#endif
        return;
    }
    wifi_configure_pins();
    context.host = host;
    context.generation = generation;
    context.peer_clock = peer_clock;
#if P4_WIFI_HOSTED_OWNER
    context.owner_boot_start = host->budget_start;
#endif
    ops.context = &context;
    ops.command = wifi_command;
    ops.budget_ok = wifi_budget;
    ops.yield = wifi_yield;
    if (host->set_clock(host, 1, P4_WIFI_SDIO_CLOCK_HZ, FALSE, &actual) &&
        wifi_budget(&context))
    {
        wifi_snapshot(before);
#if P4_WIFI_SDIO_RESET_QUERY
        /* Quiesced radio only: one RES write then CMD0/CMD5 query. No
         * continuation to selection/setup, even after a successful query. */
        success = p4_sdio_reset_query(&ops, &reset_query);
#else
        success = p4_sdio_probe_bootstrap(&ops, &result);
#endif
        identify_last = context.last;
#if P4_WIFI_SDIO_SETUP
        if (success && wifi_budget(&context))
        {
            setup_attempted = 1;
            setup_ops.context = &context;
            setup_ops.read_register = wifi_register_read;
            setup_ops.write_register = wifi_register_write;
            setup_ops.budget_ok = wifi_budget;
            setup_ops.yield = wifi_yield;
#if P4_WIFI_SDIO_4BIT_TEST
            width_ok = wifi_set_four_bit(&context);
            if (width_ok)
#endif
                setup_ok = p4_sdio_setup_function1(&setup_ops, &setup);
#if P4_WIFI_SDIO_DATA_CLOCK_HZ
            if (setup_ok && wifi_budget(&context)) {
                ULONG target = P4_WIFI_SDIO_DATA_CLOCK_HZ;
#if P4_WIFI_SDIO_HIGH_SPEED_TEST
                data_clock_ok = wifi_select_speed(&context, &target);
#endif
                data_clock_ok = data_clock_ok && host->set_clock(host,
                    P4_BOARD_WIFI_SLOT, target, FALSE, &actual) &&
                    host->slot_clock[0] == peer_clock && wifi_budget(&context);
            }
#endif
#if P4_WIFI_HOSTED_INIT
            if (setup_ok && data_clock_ok && wifi_budget(&context))
            {
                open_attempted = 1;
                open_ops.context = &context;
                open_ops.read_byte = wifi_register_read;
                open_ops.write_byte = wifi_register_write;
                open_ops.read_word = wifi_word_read;
                open_ops.write_word = wifi_word_write;
                open_ops.read_fifo = wifi_fifo_read;
                open_ops.budget_ok = wifi_budget;
                open_ops.yield = wifi_yield;
#if P4_WIFI_HOSTED_OWNER
                /* Conservative first-fragment lower bound: OPEN and config
                 * transmission must not renew an already received suffix. */
                context.owner_open_start = wifi_owner_now(&context);
                open_ok = p4_hosted_open_receive_init_preserve(&open_ops, generation,
                                                     open_buffer, 4096, &opened);
                if (open_ok)
                    open_ok = p4_hosted_rx_take_open(&owner_storage->owner.rx,
                        &opened, generation, open_buffer, 4096,
                        &owner_storage->owner.rx_result);
#else
                open_ok = p4_hosted_open_receive_init(&open_ops, generation,
                                                     open_buffer, 4096, &opened);
#endif
#if P4_WIFI_HOSTED_REPLY
                if (open_ok && wifi_tx_session(&context, generation) &&
                    wifi_budget(&context))
                {
                    reply_attempted = 1;
                    /* Pinned C6 slave sdio_slave_api.c BUFFER_NUM=20.
                     * This explicit source-profile gate is not installed
                     * binary identity; INIT's software queues are unrelated.
                     * Fresh power startup remains a physical prerequisite. */
                    if (p4_hosted_config_encode(&opened.init, open_buffer,
                                                4096, &config_size) &&
                        p4_hosted_fifo_set_pool(&opened.fifo_state, generation, 20))
                    {
                        tx_ops.context = &context;
                        tx_ops.read_word = wifi_word_read;
                        tx_ops.write_fifo = wifi_fifo_write;
                        tx_ops.session_ok = wifi_tx_session;
                        tx_ops.budget_ok = wifi_budget;
                        tx_ops.yield = wifi_yield;
                        reply_ok = p4_hosted_tx_send(&opened.fifo_state,
                            generation, &tx_ops, open_buffer, 4096, config_size,
                            !!(opened.init.capabilities & P4_HOSTED_CONFIG_CAP_CHECKSUM),
                            &sent);
#if P4_WIFI_HOSTED_OWNER
                        if (reply_ok && wifi_tx_session(&context, generation) &&
                            wifi_budget(&context)) {
                            wifi_owner_service(&context, &owner_storage->owner,
                                &owner_storage->control, &opened, &open_ops,
                                &tx_ops, &setup_ops, &setup, &restored);
                            /* Service released the bus, with ordinary cleanup
                             * or a retained terminal fence. No legacy cleanup. */
                            p4host_zero(open_buffer, 4096);
                            FreeVec(open_buffer);
                            p4host_zero(owner_storage, sizeof(*owner_storage));
                            FreeVec(owner_storage);
                            return;
                        }
#endif
#if P4_WIFI_HOSTED_MAC
                        if (reply_ok && wifi_tx_session(&context, generation) &&
                            wifi_budget(&context))
                        {
                            mac_attempted = 1;
                            /* One fresh epoch, UIDs1..4, same aggregate
                             * deadline/ledger; no retries or budget renewal. */
                            mac_ok = p4_hosted_startup_run(wlan,
                                &wifi_reference_profile, &opened.fifo_state,
                                generation, &open_ops, &tx_ops,
                                !!(opened.init.capabilities & P4_HOSTED_CONFIG_CAP_CHECKSUM),
                                open_buffer, 4096);
#if P4_WIFI_HOSTED_SCAN
                            if (mac_ok)
                            {
                                scan_attempted = 1;
                                /* Blocking reference scan uses UIDs7..9 under
                                 * the same8s aggregate operation budget. */
                                scan_ok = p4_hosted_scan_sequence_run(scan,
                                    wlan, &opened.fifo_state, generation,
                                    &open_ops, &tx_ops,
                                    !!(opened.init.capabilities & P4_HOSTED_CONFIG_CAP_CHECKSUM),
                                    open_buffer, 4096);
                            }
#endif
                        }
#endif
                    }
                    opened.fifo_poisoned = opened.fifo_state.poisoned;
                }
#endif
            }
#endif
            /* Do not renew a failed operation's budget and call it success.
             * Cleanup has its own explicit reserve under the same ownership;
             * generation changes refuse restoration rather than reset SD. */
            if (!setup.mutation_attempted
#if P4_WIFI_SDIO_4BIT_TEST
                && !context.bus_if_written
#endif
                )
                restore_ok = 1;
            else if (host->generation == context.generation &&
                     host->slot_clock[0] == peer_clock &&
                     host->set_budget(host, 0) &&
                     host->set_budget(host, 2000000UL))
            {
#if P4_WIFI_HOSTED_INIT
#if P4_WIFI_HOSTED_MAC
                /* Stop/Deinit precede CLOSE while FIFO remains available.
                 * This is the same2s cleanup reserve, never per-RPC budgets.
                 * Unknown/poisoned outcomes remain a failed gate. */
                if (wlan->entered)
                {
#if P4_WIFI_HOSTED_SCAN
                    if (scan->entered)
                        p4_hosted_scan_sequence_cleanup(scan, wlan,
                            &opened.fifo_state, generation, &open_ops, &tx_ops,
                            !!(opened.init.capabilities & P4_HOSTED_CONFIG_CAP_CHECKSUM),
                            open_buffer, 4096);
#endif
                    p4_hosted_startup_cleanup(wlan, &opened.fifo_state,
                        generation, &open_ops, &tx_ops,
                        !!(opened.init.capabilities & P4_HOSTED_CONFIG_CAP_CHECKSUM),
                        open_buffer, 4096);
                }
                opened.fifo_poisoned = opened.fifo_state.poisoned;
#endif
                if (open_attempted)
                    open_cleanup_ok = p4_hosted_open_cleanup(&open_ops, &opened);
#endif
                /* Try restoring Fn1 even if OPEN cleanup failed. Keep the
                 * same reserved budget; no silent reset or budget renewal. */
                restore_ok = !setup.mutation_attempted ||
                    p4_sdio_restore_function1(&setup_ops, &setup, &restored);
#if P4_WIFI_SDIO_4BIT_TEST
                restore_ok = wifi_restore_one_bit(&context) && restore_ok;
#endif
#if P4_WIFI_SDIO_HIGH_SPEED_TEST
                restore_ok = wifi_restore_speed(&context) && restore_ok;
#endif
            }
        }
#endif
        wifi_snapshot(after);
    }
    else
    {
        host->set_budget(host, 0);
        host->release(host);
#if P4_WIFI_HOSTED_INIT
        FreeVec(open_buffer);
#if P4_WIFI_HOSTED_MAC
        FreeVec(wlan);
#if P4_WIFI_HOSTED_SCAN
        FreeVec(scan);
#endif
#endif
#endif
        bug("[WiFi] slot1 clock failed\n");
#if P4_WIFI_HOSTED_OWNER
        FreeVec(owner_storage);
#endif
        return;
    }
    /* Snapshot before release; no MMIO or host field inspection afterward. */
    success = success && host->slot_clock[0] == peer_clock && wifi_budget(&context);
#if P4_WIFI_SDIO_SETUP
    success = success && setup_attempted && setup_ok && restore_ok;
#endif
#if P4_WIFI_HOSTED_INIT
    success = success && open_attempted && open_ok && open_cleanup_ok;
#endif
#if P4_WIFI_HOSTED_REPLY
    success = success && reply_attempted && reply_ok;
#endif
#if P4_WIFI_HOSTED_MAC
    success = success && mac_attempted && mac_ok && wlan->cleanup_success;
#endif
#if P4_WIFI_HOSTED_SCAN
    success = success && scan_attempted && scan_ok && scan->cleanup_success;
#endif
    host->set_budget(host, 0);
    host->release(host);
#if P4_WIFI_HOSTED_INIT
    /* Reporting below uses only copied metadata, never frame.payload. */
    FreeVec(open_buffer);
#endif
#if P4_WIFI_HOSTED_OWNER
    p4host_zero(owner_storage, sizeof(*owner_storage));
    FreeVec(owner_storage);
#endif
    /* Runtime console is deliberately nonblocking. Defer and pace these
     * snapshots after releasing ownership; never delay the storage peer
     * merely to print diagnostics. The captured command result is local. */
    Delay(50);
#if P4_WIFI_SDIO_4BIT_TEST
    bug("[WiFi] four-bit setup=%u Fn1=%u restore=%u ctype=%08lx\n",
        (unsigned)width_ok, (unsigned)setup_ok, (unsigned)restore_ok, after[3]);
#endif
#if P4_WIFI_SDIO_RESET_QUERY
    bug("[WiFi] reset-query ok=%u stage=%u cmd=%u\n",
        success, reset_query.stage, reset_query.command_index);
    Delay(5);
    bug("[WiFi] reset attempted=%u ack=%u error=%u\n",
        reset_query.reset_attempted, reset_query.reset_acknowledged,
        reset_query.error);
    Delay(5);
    bug("[WiFi] reset-query status=%u raw=%08x id=%08x\n",
        identify_last.status, identify_last.raw, identify_last.idstatus);
    Delay(5);
    bug("[WiFi] reset-query clock=%u R4=%08x fn=%u\n",
        actual, reset_query.response, reset_query.functions);
    Delay(5);
    bug("[WiFi] rejected R5 valid=%u value=%08x\n",
        context.rejected_r5_valid, context.rejected_r5);
#else
    bug("[WiFi] slot1 probe ok=%u stage=%u cmd=%u\n",
         success, result.stage, result.command_index);
    Delay(5);
    bug("[WiFi] bootstrap reset attempted=%u ack=%u status=%d\n",
         result.reset_attempted, result.reset_acknowledged, result.reset_status);
    Delay(5);
    bug("[WiFi] error=%u status=%u\n", result.error, identify_last.status);
    Delay(5);
    bug("[WiFi] raw=%08x id=%08x\n", identify_last.raw, identify_last.idstatus);
    Delay(5);
    bug("[WiFi] response=%08x\n", identify_last.response[0]);
    Delay(5);
    bug("[WiFi] clock=%u OCR=%08x RCA=%04x fn=%u\n",
         actual, result.ocr, result.rca, result.functions);
    Delay(5);
    bug("[WiFi] CCCR=%02x SDIO=%02x bus=%02x cap=%02x\n",
         result.cccr_revision, result.sdio_revision,
         result.bus_interface, result.capabilities);
    Delay(5);
    bug("[WiFi] enable=%02x ready=%02x CIS=%06x FBR1=%02x\n",
         result.io_enable, result.io_ready, result.cis_pointer,
         result.fbr1_interface);
#endif
#if P4_WIFI_SDIO_SETUP
    Delay(5);
    bug("[WiFi] setup attempted=%u ok=%u stage=%u error=%u\n",
        setup_attempted, setup_ok, setup.stage, setup.error);
    Delay(5);
    bug("[WiFi] setup ioe=%02x ready=%02x block=%u polls=%u\n",
        setup.observed_io_enable, setup.observed_io_ready,
        setup.observed_block_size, setup.poll_count);
    Delay(5);
    bug("[WiFi] restore ok=%u stage=%u error=%u mutated=%u\n",
        restore_ok, restored.stage, restored.error, setup.mutation_attempted);
#endif
#if P4_WIFI_HOSTED_INIT
    Delay(5);
    bug("[WiFi] INIT attempted=%u ok=%u stage=%u error=%u\n",
        open_attempted, open_ok, opened.stage, opened.error);
    Delay(5);
    bug("[WiFi] INIT polls=%u raw=%08x counter=%u consumed=%u\n",
        opened.polls, opened.raw_interrupt, opened.length_counter,
        opened.stream_consumed);
    Delay(5);
    bug("[WiFi] INIT preopen=%u ambiguous=%u poisoned=%u\n",
        opened.preopen_length_counter, opened.stream_ambiguous,
        opened.fifo_poisoned);
    Delay(5);
    bug("[WiFi] INIT chip=%02x caps=%02x bytes=%u\n",
        opened.init.chip_id, opened.init.capabilities, opened.logical_bytes);
    Delay(5);
    /* Keep each record below the bounded console's 64-byte chunk. */
    bug("[WiFi] INIT reject=%u offset=%u tag=%02x length=%u\n",
        opened.init_diagnostic.error, (unsigned)opened.init_diagnostic.offset,
        opened.init_diagnostic.tag, opened.init_diagnostic.tag_size);
    Delay(5);
    bug("[WiFi] INIT shape present=%02x payload=%u declared=%u\n",
        opened.init_diagnostic.present, (unsigned)opened.frame.payload_size,
        opened.init_diagnostic.declared_tlv_bytes);
    Delay(5);
    bug("[WiFi] INIT extra frames=%u bytes=%u discarded=%u\n",
        opened.additional_frame_count, opened.additional_frame_bytes,
        opened.additional_bytes_discarded);
    Delay(5);
    bug("[WiFi] INIT cleanup ok=%u error=%u flags=%08x\n",
        open_cleanup_ok, opened.cleanup_error, opened.cleanup_flags);
#endif
#if P4_WIFI_HOSTED_REPLY
    Delay(5);
    bug("[WiFi] reply attempted=%u ok=%u stage=%u error=%u polls=%u\n",
        reply_attempted, reply_ok, sent.stage, sent.error, sent.polls);
    Delay(5);
    bug("[WiFi] reply token=%08x logical=%u bus=%u write=%u\n",
        sent.token, sent.plan.logical_bytes, sent.plan.bus_bytes, sent.write_called);
    Delay(5);
    bug("[WiFi] reply started=%u complete=%u bytes=%u sent=%u poison=%u\n",
        sent.completion.started, sent.completion.success,
        sent.completion.completed_bytes, opened.fifo_state.tx_sent,
        opened.fifo_state.poisoned);
#endif
#if P4_WIFI_HOSTED_MAC
    /* Bits0..4: Init, Mode, Start, Stop, Deinit. Status values without their
     * valid bit are only initialized metadata, never remote acknowledgments. */
    Delay(5);
    bug("[WiFi] WLAN attempted=%02x valid=%02x written=%02x\n",
        wlan->init.attempted | (wlan->mode.attempted << 1) |
        (wlan->start.attempted << 2) | (wlan->stop.attempted << 3) |
        (wlan->deinit.attempted << 4),
        wlan->init.status_valid | (wlan->mode.status_valid << 1) |
        (wlan->start.status_valid << 2) | (wlan->stop.status_valid << 3) |
        (wlan->deinit.status_valid << 4),
        wlan->init.write_called | (wlan->mode.write_called << 1) |
        (wlan->start.write_called << 2) | (wlan->stop.write_called << 3) |
        (wlan->deinit.write_called << 4));
    Delay(5);
    bug("[WiFi] WLAN init=%u mode=%u start=%u stop=%u deinit=%u cleanup=%u\n",
        wlan->init.success, wlan->mode.success, wlan->start.success,
        wlan->stop.success, wlan->deinit.success, wlan->cleanup_success);
    Delay(5);
    bug("[WiFi] WLAN status init=%d mode=%d start=%d stop=%d deinit=%d\n",
        wlan->init.status, wlan->mode.status, wlan->start.status,
        wlan->stop.status, wlan->deinit.status);
    Delay(5);
    bug("[WiFi] WLAN error init=%u mode=%u start=%u stop=%u deinit=%u\n",
        wlan->init.error, wlan->mode.error, wlan->start.error,
        wlan->stop.error, wlan->deinit.error);
    Delay(5);
    bug("[WiFi] MAC attempted=%u ok=%u error=%u polls=%u\n",
        wlan->mac_attempted, mac_ok, wlan->mac.error, wlan->mac.polls);
    Delay(5);
    bug("[WiFi] MAC matched=%u status=%d events=%u unmatched=%u\n",
        wlan->mac.matched, wlan->mac.mac.status, wlan->mac.events,
        wlan->mac.unmatched);
    Delay(5);
    bug("[WiFi] MAC valid=%u %02x:%02x:%02x:%02x:%02x:%02x\n",
        wlan->mac.mac.valid_mac, wlan->mac.mac.mac[0], wlan->mac.mac.mac[1],
        wlan->mac.mac.mac[2], wlan->mac.mac.mac[3], wlan->mac.mac.mac[4],
        wlan->mac.mac.mac[5]);
#endif
#if P4_WIFI_HOSTED_SCAN
    Delay(5);
    bug("[WiFi] SCAN attempted=%u ok=%u aps=%u records=%u empty_workaround=%u cleanup=%u\n",
        scan_attempted, scan_ok, scan->ap_count.number,
        (unsigned)scan->aps.record_count, scan->skipped_empty_records,
        scan->cleanup_success);
    Delay(5);
    bug("[WiFi] SCAN valid start=%u count=%u records=%u stop=%u\n",
        scan->start.status_valid, scan->count.status_valid,
        scan->records.status_valid, scan->stop.status_valid);
    Delay(5);
    bug("[WiFi] SCAN status start=%d count=%d records=%d stop=%d\n",
        scan->start.status, scan->count.status,
        scan->records.status, scan->stop.status);
    Delay(5);
    bug("[WiFi] SCAN error start=%u count=%u records=%u stop=%u polls=%u\n",
        scan->start.error, scan->count.error, scan->records.error,
        scan->stop.error, scan->start.polls);
#endif
    for (snapshot_index = 0; snapshot_index < WIFI_SNAPSHOT_WORDS; ++snapshot_index)
    {
        Delay(5);
        bug("[WiFi] reg%u before=%08x after=%08x\n", snapshot_index,
             before[snapshot_index], after[snapshot_index]);
    }
    /* No inference of firmware/protocol compatibility from SDIO enumeration. */
#if P4_WIFI_HOSTED_MAC
    FreeVec(wlan);
#endif
#if P4_WIFI_HOSTED_SCAN
    FreeVec(scan);
#endif
}
#endif

/* No owner publishes ready after this. A client that attached while the
 * owner was starting is told so, which retires requests waiting for ready. */
static void wifi_owner_finished(void)
{
    struct P4WifiBase *base = wifi_resource_base;
    if (!base)
        return;
    ObtainSemaphore(&base->client_lock);
    base->owner_finished = TRUE;
    if (!base->ready && base->client && base->callbacks)
        base->callbacks->stopped(base->client);
    if (!base->ready)
        wifi_hci_stopped(base);
    ReleaseSemaphore(&base->client_lock);
}

AROS_UFH3(static ULONG, wifi_runner,
           AROS_UFPA(void *, dummy, A0),
           AROS_UFPA(LONG, argsize, D0),
           AROS_UFPA(struct ExecBase *, sysbase, A6))
{
    AROS_USERFUNC_INIT
    (void)dummy; (void)argsize; (void)sysbase;
#if P4_BOARD_WIFI_SDIO
#if P4_WIFI_HOSTED_OWNER
    if (!wifi_owner_pin())
        bug("[WiFi] owner CPU placement refused; no radio access\n");
    else
#endif
    wifi_identify();
#else
    bug("[WiFi] board has no supported SDIO radio\n");
#endif
    wifi_owner_finished();
    CloseLibrary((struct Library *)DOSBase);
    return 0;
    AROS_USERFUNC_EXIT
}

AROS_UFH3(static APTR, wifi_afterdos,
           AROS_UFPA(void *, dummy, D0),
           AROS_UFPA(BPTR, seglist, A0),
           AROS_UFPA(struct ExecBase *, sysbase, A6))
{
    AROS_USERFUNC_INIT
    (void)dummy; (void)seglist; (void)sysbase;
    DOSBase = (struct DosLibrary *)OpenLibrary("dos.library", 0);
    if (!DOSBase) {
        wifi_owner_finished();
        return NULL;
    }
    if (!CreateNewProcTags(NP_Entry, (IPTR)wifi_runner,
                           NP_Name, (IPTR)
#if P4_WIFI_HOSTED_OWNER
                           "P4 WiFi owner",
#else
                           "P4 SDIO identification",
#endif
                           NP_StackSize, 8192, NP_Priority, 0, TAG_DONE))
    {
        wifi_owner_finished();
        CloseLibrary((struct Library *)DOSBase);
        bug("[WiFi] identification process unavailable\n");
    }
    return NULL;
    AROS_USERFUNC_EXIT
}

const struct Resident wifiProbeResident =
{
    RTC_MATCHWORD, (struct Resident *)&wifiProbeResident,
    (APTR)((const char *)&wifiProbeResident + sizeof(struct Resident)),
    RTF_AFTERDOS, 1, NT_TASK, -126,
    "esp32p4 SDIO identification", "esp32p4 SDIO identification 1.0",
    &wifi_afterdos
};

/* Registration does not attest device/source safety. Keep write dispatch
 * unavailable in every unqualified build, independently of frontend state. */
static void wifi_ota_hooks_init(struct P4WifiBase *base)
{
    wifi_ota_update_enabled = FALSE;
#if P4_WIFI_HOSTED_OWNER && P4_WIFI_C6_UPDATE_RECOVERY_VERIFIED && P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED
    wifi_ota_update_enabled = TRUE;
    base->ota_submit = p4_wifi_ota_submit;
    base->ota_poll = p4_wifi_ota_poll;
    base->ota_cancel = p4_wifi_ota_cancel;
    base->ota_discard = p4_wifi_ota_discard;
#else
    base->ota_submit = NULL;
    base->ota_poll = NULL;
    base->ota_cancel = NULL;
    base->ota_discard = NULL;
#endif
}

static int P4Wifi_Init(LIBBASETYPEPTR P4WifiBase)
{
    SysBase = P4WifiBase->sysbase;
    wifi_resource_base = P4WifiBase;
    P4WifiBase->bridge_abi = P4_WIFI_DEVICE_BRIDGE_ABI;
    P4WifiBase->bridge_size = sizeof(*P4WifiBase);
    P4WifiBase->attach = wifi_device_attach;
    P4WifiBase->detach = wifi_device_detach;
    P4WifiBase->send_frame = wifi_device_send;
    P4WifiBase->scan = wifi_device_scan;
    P4WifiBase->associate = wifi_device_associate;
    P4WifiBase->disconnect = wifi_device_disconnect;
    /* Test exception is explicit accepted risk, NOT a privacy/recovery proof.
     * It grants association only; OTA registration never consumes this flag.
     * Keep release assertions false in an unqualified diagnostic build. */
    P4WifiBase->association_enabled =
        P4_WIFI_ASSOCIATION_RELEASED ? TRUE : FALSE;
    P4WifiBase->associated = FALSE;
    P4WifiBase->link_state = P4_WIFI_LINK_UNKNOWN;
    p4host_zero(&P4WifiBase->observed_ap, sizeof(P4WifiBase->observed_ap));
    p4host_zero(&P4WifiBase->confirmed_ap, sizeof(P4WifiBase->confirmed_ap));
    InitSemaphore(&P4WifiBase->client_lock);
    P4WifiBase->may_send = NULL;
    P4WifiBase->notify_work = NULL;
#if P4_WIFI_HOSTED_OWNER
    p4host_zero(&wifi_ota_queue, sizeof(wifi_ota_queue));
    InitSemaphore(&wifi_ota_queue.lock);
    InitSemaphore(&wifi_work_lock);
    P4WifiBase->notify_work = wifi_notify_work;
    P4WifiBase->may_send = wifi_may_send;
#endif
    P4WifiBase->client = NULL;
    P4WifiBase->callbacks = NULL;
    P4WifiBase->hci_attach = wifi_device_hci_attach;
    P4WifiBase->hci_detach = wifi_device_hci_detach;
    P4WifiBase->hci_send = wifi_device_hci_send;
    P4WifiBase->hci_client = NULL;
    P4WifiBase->hci_callbacks = NULL;
    P4WifiBase->hci_bt_state = P4_WIFI_BT_OFF;
    P4WifiBase->ready = FALSE;
    P4WifiBase->owner_finished = FALSE;
    P4WifiBase->runtime = NULL;
    P4WifiBase->owner_task = NULL;
    P4WifiBase->maintenance_request = wifi_maintenance_request;
    P4WifiBase->maintenance_poll = wifi_maintenance_poll;
    P4WifiBase->maintenance_release = wifi_maintenance_release;
    P4WifiBase->maintenance_discover = wifi_maintenance_discover;
    P4WifiBase->maintenance_discovery_poll = wifi_maintenance_discovery_poll;
    P4WifiBase->maintenance_fence = wifi_maintenance_fence;
    P4WifiBase->maintenance_fence_mode = 0;
    P4WifiBase->maintenance_task = NULL;
    P4WifiBase->maintenance_token = 0;
    P4WifiBase->maintenance_state = P4_WIFI_MAINT_IDLE;
    P4WifiBase->maintenance_started = 0;
    wifi_ota_hooks_init(P4WifiBase);
    return TRUE;
}
ADD2INITLIB(P4Wifi_Init, 0)
