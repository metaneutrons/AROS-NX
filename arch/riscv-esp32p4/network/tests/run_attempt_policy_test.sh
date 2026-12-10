#!/bin/sh
# Model check: typed attempts attribute C6 events by queue order.
set -eu
network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/attempt-policy.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -pedantic -I "$network_dir" \
    "$network_dir/tests/attempt_policy_test.c" -o "$tmpdir/attempt"
"$tmpdir/attempt"
