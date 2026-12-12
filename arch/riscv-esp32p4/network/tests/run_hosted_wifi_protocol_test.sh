#!/bin/sh
set -eu

network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir="$network_dir/tests"
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/hosted-wifi-protocol.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

cc -std=c99 -Wall -Wextra -Werror -pedantic \
    -I "$network_dir" \
    "$test_dir/hosted_wifi_protocol_test.c" \
    "$network_dir/hosted_wifi.c" \
    "$network_dir/hosted_rpc.c" \
    -o "$tmpdir/hosted_wifi_protocol_test"

"$tmpdir/hosted_wifi_protocol_test"
