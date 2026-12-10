#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../../.." && pwd)
network_dir="$repo_root/arch/riscv-esp32p4/network"
test_dir="$network_dir/tests"
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/hosted-rx.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

cc -std=c99 -Wall -Wextra -Werror -Wmissing-field-initializers -pedantic \
    -I "$network_dir" \
    "$test_dir/hosted_rx_snapshot_test.c" \
    "$network_dir/hosted_rx.c" \
    "$network_dir/hosted_open.c" \
    "$network_dir/hosted_fifo.c" \
    "$network_dir/sdio_commands.c" \
    "$network_dir/hosted_epoch_reassembly.c" \
    "$network_dir/hosted_inbox.c" \
    "$network_dir/hosted_frames.c" \
    "$network_dir/hosted_hci.c" \
    "$network_dir/hosted_wire.c" \
    "$network_dir/hosted_rpc.c" \
    "$network_dir/hosted_serial.c" \
    "$network_dir/hosted_init.c" \
    -o "$tmpdir/hosted_rx_snapshot_test"

"$tmpdir/hosted_rx_snapshot_test"
