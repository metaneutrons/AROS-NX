/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
/* What S2_SETOPTIONS accepts from WirelessManager (association_options.h). */
#include <stdio.h>
#include <string.h>

#define bug(...) ((void)0)
#include "association_options.h"

static int failures;

/* The RSN IE wpa_supplicant 0.6 builds: CCMP/CCMP, one AKM, no 802.11w,
 * so the capabilities are zero. */
static const UBYTE rsn_psk[] = {
    48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4,
    1, 0, 0, 15, 172, 2, 0, 0
};
static const UBYTE rsn_sae[] = {
    48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4,
    1, 0, 0, 15, 172, 8, 0, 0
};
static const UBYTE rsn_psk_sha256[] = {
    48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4,
    1, 0, 0, 15, 172, 6, 0, 0
};
static const UBYTE rsn_sae_mfpc[] = {
    48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4,
    1, 0, 0, 15, 172, 8, 0x80, 0
};

/* A PMK whose hex form is easy to check: 00 01 ... 1f. */
static UBYTE pmk[32];

static BOOL run(const UBYTE *ie, const char *passphrase, const UBYTE *key,
                struct p4_wifi_association_target *t)
{
    struct TagItem tags[9];
    ULONG n = 0;
    tags[n].ti_Tag = S2INFO_SSID; tags[n++].ti_Data = (IPTR)"Lab";
    tags[n].ti_Tag = S2INFO_PortType; tags[n++].ti_Data = S2PORT_MANAGED;
    tags[n].ti_Tag = S2INFO_Channel; tags[n++].ti_Data = 6;
    tags[n].ti_Tag = S2INFO_WPAInfo; tags[n++].ti_Data = (IPTR)ie;
    tags[n].ti_Tag = S2INFO_AuthTypes; tags[n++].ti_Data = 1;
    if (passphrase) {
        tags[n].ti_Tag = S2INFO_Passphrase;
        tags[n++].ti_Data = (IPTR)passphrase;
    }
    if (key) {
        tags[n].ti_Tag = S2INFO_PMK;
        tags[n++].ti_Data = (IPTR)key;
    }
    tags[n].ti_Tag = TAG_DONE; tags[n].ti_Data = 0;
    return p4wlan_copy_association_options(t, tags);
}

static void expect(const char *name, BOOL ok, BOOL want)
{
    if (ok != want) {
        fprintf(stderr, "FAIL %s\n", name);
        ++failures;
    }
}

int main(void)
{
    struct p4_wifi_association_target t;
    ULONG i;

    for (i = 0; i < 32; ++i)
        pmk[i] = (UBYTE)i;

    expect("open", run(NULL, NULL, NULL, &t), TRUE);
    expect("open authmode", t.authmode == 0 && !t.fullmac_profile, TRUE);

    expect("PSK", run(rsn_psk, NULL, pmk, &t), TRUE);
    expect("PSK target", t.authmode == 3 && !t.fullmac_profile &&
           !t.pmf_required && !t.sae_pwe_h2e && t.password_length == 64 &&
           !memcmp(t.password, "000102030405060708090a0b0c0d0e0f"
                               "101112131415161718191a1b1c1d1e1f", 64),
           TRUE);

    expect("SAE", run(rsn_sae, "correct horse", NULL, &t), TRUE);
    expect("SAE target", t.authmode == 6 &&
           t.fullmac_profile == P4_WIFI_FULLMAC_SAE_CCMP_PMF &&
           t.pmf_required == 1 && t.sae_pwe_h2e == 3 &&
           t.password_length == 13 && !memcmp(t.password, "correct horse", 13),
           TRUE);

    /* Counter-probes: each is refused and leaves the target zero. */
    expect("SAE without passphrase", run(rsn_sae, NULL, NULL, &t), FALSE);
    expect("refusal wipes", t.authmode == 0 && t.password_length == 0 &&
           t.ssid_length == 0, TRUE);
    expect("SAE with PMK", run(rsn_sae, NULL, pmk, &t), FALSE);
    expect("SAE with both", run(rsn_sae, "correct horse", pmk, &t), FALSE);
    expect("PSK without PMK", run(rsn_psk, NULL, NULL, &t), FALSE);
    expect("PSK with passphrase", run(rsn_psk, "correct horse", NULL, &t),
           FALSE);
    expect("passphrase without IE", run(NULL, "correct horse", NULL, &t),
           FALSE);
    expect("PMK without IE", run(NULL, NULL, pmk, &t), FALSE);
    expect("PSK-SHA256", run(rsn_psk_sha256, NULL, pmk, &t), FALSE);
    expect("capability bits", run(rsn_sae_mfpc, "correct horse", NULL, &t),
           FALSE);
    expect("short passphrase", run(rsn_sae, "short", NULL, &t), FALSE);

    if (failures)
        return 1;
    printf("association options: all cases passed\n");
    return 0;
}
