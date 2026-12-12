/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_AUTH_POLICY_H
#define P4_WIFI_AUTH_POLICY_H

/* ESP-IDF wifi_auth_mode_t values used by the legacy (non-FullMAC) path. */
#define P4_WIFI_AUTH_OPEN           0L
#define P4_WIFI_AUTH_WPA2_PSK       3L
#define P4_WIFI_AUTH_WPA3_PSK       6L
#define P4_WIFI_AUTH_WPA2_WPA3_PSK  7L

/* A legacy request is either open (0) or WPA2-PSK (3). AP-info reports the
 * BSS mode, so a WPA2 request also accepts a WPA2/WPA3 transition BSS (7).
 * A pure WPA3 BSS (6) or anything below WPA2 is refused. */
static inline int p4_wifi_legacy_bss_auth_ok(unsigned long target, long bss)
{
    if (target == (unsigned long)P4_WIFI_AUTH_OPEN)
        return bss == P4_WIFI_AUTH_OPEN;
    if (target == (unsigned long)P4_WIFI_AUTH_WPA2_PSK)
        return bss == P4_WIFI_AUTH_WPA2_PSK ||
               bss == P4_WIFI_AUTH_WPA2_WPA3_PSK;
    return 0;
}

/* STA_CONNECTED reports the negotiated mode, never the transition mode
 * itself. It equals the BSS mode, except that a transition BSS negotiates
 * either WPA2 or SAE. */
static inline int p4_wifi_bss_link_auth_consistent(long bss, long link)
{
    if (link == P4_WIFI_AUTH_WPA2_WPA3_PSK) return 0;
    return bss == link ||
           (bss == P4_WIFI_AUTH_WPA2_WPA3_PSK &&
            (link == P4_WIFI_AUTH_WPA2_PSK || link == P4_WIFI_AUTH_WPA3_PSK));
}

static inline int p4_wifi_legacy_link_auth_ok(unsigned long target, long bss,
                                              long link)
{
    return p4_wifi_legacy_bss_auth_ok(target, bss) &&
           p4_wifi_bss_link_auth_consistent(bss, link);
}

#endif
