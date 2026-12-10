#!/bin/sh
set -eu

network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir="$network_dir/tests"
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/scan-projection.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

cc -std=c99 -Wall -Wextra -Werror -pedantic -I "$network_dir" \
    "$test_dir/scan_projection_test.c" -o "$tmpdir/scan_projection_test"
"$tmpdir/scan_projection_test"
