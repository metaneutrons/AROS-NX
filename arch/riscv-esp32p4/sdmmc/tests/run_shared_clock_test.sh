#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=${CC:-cc}
"$cc" -std=c99 -Wall -Wextra -Werror -I"$src" -c "$src/clock_plan.c" -o "$tmp/default.o"
"$cc" -std=c99 -Wall -Wextra -Werror -I"$src" -DP4SDMMC_INITIAL_HOST_DIV=4 \
    -Dp4sdmmc_clock_plan=p4sdmmc_fixed_clock_plan -c "$src/clock_plan.c" -o "$tmp/fixed.o"
"$cc" -std=c99 -Wall -Wextra -Werror -I"$src" "$src/tests/shared_clock_test.c" \
    "$tmp/default.o" "$tmp/fixed.o" -o "$tmp/test"
"$tmp/test"
