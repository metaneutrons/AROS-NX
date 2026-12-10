#!/bin/sh
set -eu

network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir="$network_dir/tests"
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/hosted-wifi-pending.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

cc -std=c99 -Wall -Wextra -Werror -pedantic \
    -I "$network_dir" \
    "$test_dir/hosted_wifi_pending_test.c" \
    "$network_dir/hosted_pending.c" \
    "$network_dir/hosted_wifi.c" \
    "$network_dir/hosted_rpc.c" \
    "$network_dir/hosted_serial.c" \
    "$network_dir/hosted_tx.c" \
    "$network_dir/hosted_fifo.c" \
    "$network_dir/sdio_commands.c" \
    "$network_dir/hosted_wire.c" \
    "$network_dir/hosted_request_ids.c" \
    "$network_dir/hosted_init.c" \
    "$network_dir/hosted_ota.c" \
    -o "$tmpdir/hosted_wifi_pending_test"

"$tmpdir/hosted_wifi_pending_test"
