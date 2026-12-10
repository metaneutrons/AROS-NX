#!/bin/sh
set -eu

network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir="$network_dir/tests"
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/hosted-owner.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

cc -std=c99 -Wall -Wextra -Werror -pedantic \
    -I "$network_dir" \
    "$test_dir/hosted_owner_test.c" \
    "$network_dir/hosted_owner.c" \
    "$network_dir/hosted_pending.c" \
    "$network_dir/hosted_request_ids.c" \
    "$network_dir/hosted_rx.c" \
    "$network_dir/hosted_open.c" \
    "$network_dir/hosted_epoch_reassembly.c" \
    "$network_dir/hosted_inbox.c" \
    "$network_dir/hosted_frames.c" \
    "$network_dir/hosted_hci.c" \
    "$network_dir/hosted_fifo.c" \
    "$network_dir/sdio_commands.c" \
    "$network_dir/hosted_tx.c" \
    "$network_dir/hosted_rpc.c" \
    "$network_dir/hosted_serial.c" \
    "$network_dir/hosted_wire.c" \
    "$network_dir/hosted_scan.c" \
    "$network_dir/hosted_ota.c" \
    "$network_dir/hosted_init.c" \
    -o "$tmpdir/hosted_owner_test"

"$tmpdir/hosted_owner_test"
