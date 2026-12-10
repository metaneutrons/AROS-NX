/* Copyright (C) 2026, The AROS Development Team. All rights reserved. */
/* Compiled once per flag combination by run_release_gate_test.sh. */
#include "fullmac_policy.h"

#if P4_WIFI_ASSOCIATION_RELEASED != EXPECT_ASSOCIATION
#error "association release differs from the expected gate value"
#endif

int main(void) { return 0; }
