/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
#include <stdio.h>
#include "auth_policy.h"

static int failures;

static void expect(int got, int want, const char *what, long a, long b, long c)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s(%ld,%ld,%ld)=%d want %d\n", what, a, b, c, got, want);
        ++failures;
    }
}

int main(void)
{
    static const long modes[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, -1 };
    unsigned t, b, l;
    for (t = 0; t < sizeof(modes) / sizeof(modes[0]); ++t)
        for (b = 0; b < sizeof(modes) / sizeof(modes[0]); ++b) {
            long target = modes[t], bss = modes[b];
            int bss_ok = (target == 0 && bss == 0) ||
                         (target == 3 && (bss == 3 || bss == 7));
            expect(p4_wifi_legacy_bss_auth_ok((unsigned long)target, bss), bss_ok,
                   "bss", target, bss, 0);
            for (l = 0; l < sizeof(modes) / sizeof(modes[0]); ++l) {
                long link = modes[l];
                /* Open stays open; WPA2 accepts WPA2, or SAE only on a
                 * transition BSS. Never a downgrade, never SAE on pure WPA2. */
                int want = (target == 0 && bss == 0 && link == 0) ||
                           (target == 3 && bss == 3 && link == 3) ||
                           (target == 3 && bss == 7 && (link == 3 || link == 6));
                expect(p4_wifi_legacy_link_auth_ok((unsigned long)target, bss, link),
                       want, "link", target, bss, link);
            }
        }
    /* The observed regression: WPA2 profile, transition BSS, SAE link. */
    expect(p4_wifi_legacy_link_auth_ok(3, 7, 6), 1, "regression", 3, 7, 6);
    if (failures) return 1;
    puts("auth policy: all cases passed");
    return 0;
}
