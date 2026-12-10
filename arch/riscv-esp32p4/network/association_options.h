/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4WLAN_ASSOCIATION_OPTIONS_H
#define P4WLAN_ASSOCIATION_OPTIONS_H

#include "device_bridge.h"
#include <devices/sana2wireless.h>
#include <utility/tagitem.h>

/* A leave request is a standalone command, never mixed with credentials or
 * a new profile. Effective tags and TAG_MORE/SKIP share one bounded budget. */
static BOOL p4wlan_disassociate_options(const struct TagItem *tags)
{
    ULONG visited = 0;
    BOOL seen = FALSE;
    while (tags && visited < 128u) {
        ULONG tag = tags->ti_Tag;
        IPTR data = tags->ti_Data;
        ++tags;
        ++visited;
        if (tag == TAG_DONE) return seen;
        if (tag == TAG_IGNORE) continue;
        if (tag == TAG_MORE) {
            tags = (const struct TagItem *)data;
            if (!tags) return seen;
            continue;
        }
        if (tag == TAG_SKIP) {
            IPTR address = (IPTR)tags;
            if (data > 128u - visited ||
                data > (~(IPTR)0 - address) / sizeof(*tags)) return FALSE;
            tags = (const struct TagItem *)(address + data * sizeof(*tags));
            visited += (ULONG)data;
            continue;
        }
        if (tag != S2INFO_Disassociate || data != TRUE || seen) return FALSE;
        seen = TRUE;
    }
    return FALSE;
}

/* S2INFO_WPAInfo is the RSN IE that WirelessManager built for this
 * association; like every IE it carries its own length in ie[1], which is
 * how WirelessManager and other drivers read it too. It is read only during
 * the call and never retained. This profile deliberately refuses WPA1,
 * mixed suites, enterprise, FT, SAE, PMF and cached PMKIDs. */
static BOOL p4wlan_rsn_psk_ccmp(const UBYTE *ie)
{
    static const UBYTE prefix[] = {
        48, 0, 1, 0,             /* RSN element, length checked separately */
        0, 15, 172, 4,          /* group CCMP */
        1, 0, 0, 15, 172, 4,    /* one pairwise CCMP */
        1, 0, 0, 15, 172, 2     /* one AKM PSK */
    };
    ULONG i, extent;
    if (!ie || ie[0] != 48)
        return FALSE;
    extent = (ULONG)ie[1] + 2u;
    if (extent != 20 && extent != 22 && extent != 24)
        return FALSE;
    for (i = 0; i < sizeof(prefix); ++i)
        if (i != 1 && ie[i] != prefix[i])
            return FALSE;
    /* Supported RSN capabilities: preauthentication and replay counters only.
     * No no-pairwise, peerkey, PMF, SPP, extended key IDs or reserved bits. */
    if (ie[1] >= 20 && ((ie[20] & ~0x3du) || ie[21]))
        return FALSE;
    /* A trailing, explicitly empty PMKID list is representable; keys aren't. */
    if (ie[1] == 22 && (ie[22] || ie[23]))
        return FALSE;
    return TRUE;
}

static void p4wlan_options_wipe(struct p4_wifi_association_target *target)
{
    volatile UBYTE *p = (volatile UBYTE *)target;
    ULONG n = sizeof(*target);
    while (n--)
        *p++ = 0;
}

/* WirelessManager passes WPA_AUTH_ALG_OPEN (bit0), not an S2-auth enum.
 * Insist on that exact value; never infer a cipher from auth-alg alone.
 * S2INFO_PMK, the 32-byte PMK, is only sent once the device has said that
 * it runs the 4-way handshake (S2_GETWIRELESSCAPS). The C6 takes it as 64
 * hex digits in its password field, so it does not derive it again. A
 * protected network without a PMK is refused.
 * Success produces one owned target. Failure leaves the entire output zero.
 * TAG_MORE cycles and TAG_SKIP are bounded by one 128-item traversal budget. */
static BOOL p4wlan_copy_association_options(
    struct p4_wifi_association_target *target, const struct TagItem *tags)
{
    ULONG visited = 0, seen = 0, i;
    const UBYTE *wpa_ie = NULL;
    BOOL ended = FALSE;
    enum { SSID = 1, BSSID = 2, PORT = 4, CHANNEL = 8, AUTH = 16,
           WPA = 32, PMK = 64 };
    if (!target)
        return FALSE;
    p4wlan_options_wipe(target);
    if (!tags)
        return FALSE;
    while (tags && visited < 128u) {
        ULONG tag = tags->ti_Tag, bit = 0;
        IPTR data = tags->ti_Data;
        ++tags;
        ++visited;
        if (tag == TAG_DONE) { ended = TRUE; break; }
        if (tag == TAG_IGNORE) continue;
        if (tag == TAG_MORE) {
            tags = (const struct TagItem *)data;
            if (!tags) ended = TRUE; /* standard TAG_MORE(NULL) termination */
            continue;
        }
        if (tag == TAG_SKIP) {
            IPTR address = (IPTR)tags, skip = data;
            if (skip > 128u - visited ||
                skip > (~(IPTR)0 - address) / sizeof(*tags))
                goto refused;
            tags = (const struct TagItem *)(address + skip * sizeof(*tags));
            visited += (ULONG)skip;
            continue;
        }
        switch (tag) {
        case S2INFO_SSID: bit = SSID; break;
        case S2INFO_BSSID: bit = BSSID; break;
        case S2INFO_PortType: bit = PORT; break;
        case S2INFO_Channel: bit = CHANNEL; break;
        case S2INFO_AuthTypes: bit = AUTH; break;
        case S2INFO_WPAInfo: bit = WPA; break;
        case S2INFO_PMK: bit = PMK; break;
        default: goto refused;
        }
        if (seen & bit) goto refused;
        seen |= bit;
        if (bit == SSID) {
            const UBYTE *s = (const UBYTE *)data;
            if (!s) goto refused;
            for (i = 0; i < 32u && s[i]; ++i) target->ssid[i] = s[i];
            if (!i || (i == 32u && s[i])) goto refused;
            target->ssid_length = i;
        } else if (bit == BSSID) {
            const UBYTE *b = (const UBYTE *)data;
            UBYTE nonzero = 0;
            if (!b) goto refused;
            for (i = 0; i < 6; ++i) { target->bssid[i] = b[i]; nonzero |= b[i]; }
            if (!nonzero || (b[0] & 1u)) goto refused;
            target->bssid_set = TRUE;
        } else if (bit == PORT) {
            if (data != S2PORT_MANAGED) goto refused;
        } else if (bit == CHANNEL) {
            if (data > 14u) goto refused;
            target->channel = (ULONG)data;
        } else if (bit == AUTH) {
            if (data != 1u) goto refused;
        } else if (bit == WPA) {
            /* Validated after the loop, once all tags are known. */
            wpa_ie = (const UBYTE *)data;
        } else {
            static const char hex[] = "0123456789abcdef";
            const UBYTE *k = (const UBYTE *)data;
            if (!k) goto refused;
            for (i = 0; i < 32u; ++i) {
                target->password[2 * i] = hex[k[i] >> 4];
                target->password[2 * i + 1] = hex[k[i] & 15u];
            }
            target->password_length = 64u;
        }
    }
    if (!ended || (seen & (SSID | PORT | AUTH | WPA)) !=
                            (SSID | PORT | AUTH | WPA)) goto refused;
    if (wpa_ie && !p4wlan_rsn_psk_ccmp(wpa_ie)) goto refused;
    if ((wpa_ie != NULL) != (target->password_length != 0)) {
        if (wpa_ie)
            bug("[esphosted] A WPA network needs its PMK\n");
        goto refused;
    }
    target->authmode = wpa_ie ? 3u : 0u;
    return TRUE;
refused:
    p4wlan_options_wipe(target);
    return FALSE;
}

#endif
