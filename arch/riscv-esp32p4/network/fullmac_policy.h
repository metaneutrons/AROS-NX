/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#ifndef P4_WIFI_FULLMAC_POLICY_H
#define P4_WIFI_FULLMAC_POLICY_H

#ifndef P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED
#define P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED 0
#endif
#ifndef P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED
#define P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED 0
#endif
#ifndef P4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED
#define P4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED 0
#endif
/* Release decision, not evidence: the C6 firmware ships with the board and
 * is not provisioned by AROS, so its credential handling cannot be verified
 * for every installed peer. Declaring it a trust boundary releases
 * association with the passphrase from WirelessManager. The host side
 * still requests RAM-only configuration storage. It never grants C6 update
 * permission and never substitutes for the host (P4) privacy/recovery
 * assertion. */
#ifndef P4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY
#define P4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY 0
#endif
#define P4_WIFI_C6_ASSOCIATION_RELEASED \
    (P4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED || \
     P4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY)
#define P4_WIFI_ASSOCIATION_RELEASED \
    ((P4_WIFI_C6_ASSOCIATION_RELEASED && \
      P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED) || \
     P4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED)

#endif
