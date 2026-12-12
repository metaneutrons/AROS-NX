#ifndef P4WLAN_SCAN_PROJECTION_H
#define P4WLAN_SCAN_PROJECTION_H

/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */

#include "hosted_scan.h"

/*
 * The C6 reports a scan result as wifi_ap_record_t fields, not as the
 * Beacon/Probe Response IEs. WirelessManager matches a network against its
 * configuration by the WPA and RSN IEs it finds in S2INFO_InfoElements, so
 * build those IEs from the reported fields.
 *
 * Security enum values follow the pinned ESP-Hosted IDF 5.4.3 source:
 * idf-5.4.3/components/esp_wifi/include/esp_wifi_types_generic.h:84-104
 * (WIFI_AUTH_*) and :261-275 (WIFI_CIPHER_TYPE_*). The slave copies these
 * wifi_ap_record_t fields without translation to WifiApRecord in
 * esp_hosted/examples/slave/main/slave_control.c:1156-1163.
 *
 * Only exact tuples with one data cipher each (TKIP=3 or CCMP=4) get a
 * WPA or RSN IE. TKIP_CCMP=5 means either cipher and is not expanded.
 * Anything else is reported as a protected network without an IE, which
 * WirelessManager does not select for a WPA network.
 */

/* SSID IE (2 + 32), RSN IE with two AKMs and capabilities (2 + 24) and
 * WPA IE (2 + 22). */
#define P4WLAN_SCAN_IE_MAX 84u

static ULONG p4wlan_scan_put_suite(UBYTE *ie, ULONG at, BOOL rsn, UBYTE type)
{
    if (rsn) {
        ie[at] = 0x00; ie[at + 1] = 0x0f; ie[at + 2] = 0xac;
    } else {
        ie[at] = 0x00; ie[at + 1] = 0x50; ie[at + 2] = 0xf2;
    }
    ie[at + 3] = type;
    return at + 4;
}

/* One WPA (vendor) or RSN IE with one group and one pairwise cipher. akm2
 * is a second AKM or zero; capabilities are written only for RSN and only
 * when nonzero. Returns the bytes written. */
static ULONG p4wlan_scan_put_wpa_ie(UBYTE *ie, BOOL rsn, UBYTE group,
                                    UBYTE pairwise, UBYTE akm, UBYTE akm2,
                                    UWORD capabilities)
{
    ULONG at = 2;
    if (!rsn) {
        at = p4wlan_scan_put_suite(ie, at, FALSE, 1);
    }
    ie[at++] = 1;                       /* version 1, little endian */
    ie[at++] = 0;
    at = p4wlan_scan_put_suite(ie, at, rsn, group);
    ie[at++] = 1;                       /* one pairwise cipher */
    ie[at++] = 0;
    at = p4wlan_scan_put_suite(ie, at, rsn, pairwise);
    ie[at++] = akm2 ? 2 : 1;
    ie[at++] = 0;
    at = p4wlan_scan_put_suite(ie, at, rsn, akm);
    if (akm2)
        at = p4wlan_scan_put_suite(ie, at, rsn, akm2);
    if (rsn && capabilities) {
        ie[at++] = (UBYTE)capabilities;
        ie[at++] = (UBYTE)(capabilities >> 8);
    }
    ie[0] = rsn ? 48 : 221;
    ie[1] = (UBYTE)(at - 2);
    return at;
}

/* Writes the SSID IE and any WPA/RSN IE for the record to ies, which holds
 * P4WLAN_SCAN_IE_MAX bytes, and returns their length. *privacy tells
 * whether the network is protected. */
static ULONG p4wlan_scan_ies(const struct p4_hosted_scan_record *record,
                             UBYTE *ies, BOOL *privacy)
{
    /* RSN and WPA AKM suite types: PSK = 2, SAE = 8. MFPC = bit 7 and
     * MFPR = bit 6 of the RSN capabilities. */
    const UWORD mfpc = 0x0080, mfpr = 0x0040;
    int32_t authmode = record->authmode;
    int32_t pairwise_cipher = record->pairwise_cipher;
    int32_t group_cipher = record->group_cipher;
    ULONG length, i, ssid_size = record->ssid_size;
    UBYTE pairwise, group;

    if (ssid_size > 32)
        ssid_size = 32;
    ies[0] = 0;
    ies[1] = (UBYTE)ssid_size;
    for (i = 0; i < ssid_size; ++i)
        ies[2 + i] = record->ssid[i];
    length = 2 + ssid_size;

    /* WIFI_AUTH_OPEN=0, WIFI_CIPHER_TYPE_NONE=0. */
    *privacy = !(authmode == 0 && pairwise_cipher == 0 && group_cipher == 0);
    if (!*privacy)
        return length;

    if (pairwise_cipher != 3 && pairwise_cipher != 4)
        return length;
    if (group_cipher != 3 && group_cipher != 4)
        return length;
    /* The cipher suite types are TKIP = 2 and CCMP = 4 in both IEs. */
    pairwise = pairwise_cipher == 3 ? 2 : 4;
    group = group_cipher == 3 ? 2 : 4;

    switch (authmode) {
    case 2:                             /* WIFI_AUTH_WPA_PSK */
        length += p4wlan_scan_put_wpa_ie(ies + length, FALSE, group,
                                         pairwise, 2, 0, 0);
        break;
    case 3:                             /* WIFI_AUTH_WPA2_PSK */
        length += p4wlan_scan_put_wpa_ie(ies + length, TRUE, group,
                                         pairwise, 2, 0, 0);
        break;
    case 4:                             /* WIFI_AUTH_WPA_WPA2_PSK */
        length += p4wlan_scan_put_wpa_ie(ies + length, TRUE, group,
                                         pairwise, 2, 0, 0);
        length += p4wlan_scan_put_wpa_ie(ies + length, FALSE, group,
                                         pairwise, 2, 0, 0);
        break;
    case 6:                             /* WIFI_AUTH_WPA3_PSK: SAE only */
        if (pairwise == 4 && group == 4)
            length += p4wlan_scan_put_wpa_ie(ies + length, TRUE, 4, 4, 8, 0,
                                             mfpc | mfpr);
        break;
    case 7:                             /* WIFI_AUTH_WPA2_WPA3_PSK */
        if (pairwise == 4 && group == 4)
            length += p4wlan_scan_put_wpa_ie(ies + length, TRUE, 4, 4, 2, 8,
                                             mfpc);
        break;
    default:
        break;
    }
    return length;
}

#endif /* P4WLAN_SCAN_PROJECTION_H */
