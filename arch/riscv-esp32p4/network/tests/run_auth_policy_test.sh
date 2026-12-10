#!/bin/sh
# Legacy WPA2 acceptance of WPA2/WPA3 transition networks.
set -eu
network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/auth-policy.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -pedantic -I "$network_dir" \
    "$network_dir/tests/auth_policy_test.c" -o "$tmpdir/auth"
"$tmpdir/auth"
