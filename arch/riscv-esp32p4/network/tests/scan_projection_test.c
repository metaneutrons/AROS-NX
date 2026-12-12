/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
/* The WPA and RSN IEs built from a C6 scan record (scan_projection.h). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t UBYTE;
typedef uint16_t UWORD;
typedef uint32_t ULONG;
typedef int BOOL;
#define TRUE 1
#define FALSE 0

#include "scan_projection.h"

static int failures;

static void expect(const char *name, int32_t authmode, int32_t pairwise,
                   int32_t group, BOOL privacy, const UBYTE *ies,
                   ULONG length)
{
    struct p4_hosted_scan_record record;
    UBYTE out[P4WLAN_SCAN_IE_MAX + 8];
    BOOL got_privacy = !privacy;
    ULONG got;

    memset(&record, 0, sizeof(record));
    memcpy(record.ssid, "Lab", 3);
    record.ssid_size = 3;
    record.authmode = authmode;
    record.pairwise_cipher = pairwise;
    record.group_cipher = group;
    memset(out, 0xee, sizeof(out));
    got = p4wlan_scan_ies(&record, out, &got_privacy);
    if (got != length || got_privacy != privacy ||
        memcmp(out, ies, length) != 0 || out[length] != 0xee) {
        fprintf(stderr, "FAIL %s: length %lu privacy %d\n", name,
                (unsigned long)got, got_privacy);
        ++failures;
    }
}

#define SSID 0, 3, 'L', 'a', 'b'
#define RSN(x) 0x00, 0x0f, 0xac, (x)
#define WPA(x) 0x00, 0x50, 0xf2, (x)

int main(void)
{
    static const UBYTE open_ies[] = { SSID };
    static const UBYTE wpa2[] = { SSID, 48, 18, 1, 0, RSN(4), 1, 0, RSN(4),
                                  1, 0, RSN(2) };
    static const UBYTE wpa2_tkip_group[] = { SSID, 48, 18, 1, 0, RSN(2),
                                             1, 0, RSN(4), 1, 0, RSN(2) };
    static const UBYTE wpa1[] = { SSID, 221, 22, WPA(1), 1, 0, WPA(2), 1, 0,
                                  WPA(2), 1, 0, WPA(2) };
    static const UBYTE mixed[] = { SSID, 48, 18, 1, 0, RSN(4), 1, 0, RSN(4),
                                   1, 0, RSN(2),
                                   221, 22, WPA(1), 1, 0, WPA(4), 1, 0,
                                   WPA(4), 1, 0, WPA(2) };
    static const UBYTE transition[] = { SSID, 48, 24, 1, 0, RSN(4), 1, 0,
                                        RSN(4), 2, 0, RSN(2), RSN(8),
                                        0x80, 0x00 };
    static const UBYTE wpa3[] = { SSID, 48, 20, 1, 0, RSN(4), 1, 0, RSN(4),
                                  1, 0, RSN(8), 0xc0, 0x00 };
    struct p4_hosted_scan_record record;
    UBYTE out[P4WLAN_SCAN_IE_MAX];
    BOOL privacy;

    expect("open", 0, 0, 0, FALSE, open_ies, sizeof(open_ies));
    expect("WPA2-PSK CCMP", 3, 4, 4, TRUE, wpa2, sizeof(wpa2));
    expect("WPA2-PSK TKIP group", 3, 4, 3, TRUE, wpa2_tkip_group,
           sizeof(wpa2_tkip_group));
    expect("WPA-PSK TKIP", 2, 3, 3, TRUE, wpa1, sizeof(wpa1));
    expect("WPA/WPA2-PSK CCMP", 4, 4, 4, TRUE, mixed, sizeof(mixed));
    expect("WPA2/WPA3 transition", 7, 4, 4, TRUE, transition,
           sizeof(transition));
    expect("WPA3-SAE", 6, 4, 4, TRUE, wpa3, sizeof(wpa3));
    /* Counter-probes: no IE where the ciphers are not one each. */
    expect("TKIP_CCMP pairwise", 3, 5, 4, TRUE, open_ies, sizeof(open_ies));
    expect("WEP", 1, 1, 1, TRUE, open_ies, sizeof(open_ies));
    expect("WPA3 with TKIP group", 6, 4, 3, TRUE, open_ies,
           sizeof(open_ies));
    expect("enterprise", 5, 4, 4, TRUE, open_ies, sizeof(open_ies));

    /* A full 32-byte SSID and the largest IE set fit the buffer. */
    memset(&record, 0, sizeof(record));
    memset(record.ssid, 'x', sizeof(record.ssid));
    record.ssid_size = 32;
    record.authmode = 4;
    record.pairwise_cipher = 4;
    record.group_cipher = 4;
    if (p4wlan_scan_ies(&record, out, &privacy) > P4WLAN_SCAN_IE_MAX) {
        fprintf(stderr, "FAIL largest IE set exceeds P4WLAN_SCAN_IE_MAX\n");
        ++failures;
    }

    if (failures)
        return 1;
    printf("scan projection: all cases passed\n");
    return 0;
}
