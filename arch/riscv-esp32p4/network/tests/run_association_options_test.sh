#!/bin/sh
# What S2_SETOPTIONS accepts, built on the host against stub AROS types.
set -eu

network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir="$network_dir/tests"
include_dir=$(CDPATH= cd -- "$network_dir/../../../compiler/include" && pwd)
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/association-options.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

mkdir -p "$tmpdir/exec" "$tmpdir/utility" "$tmpdir/devices"
cat > "$tmpdir/exec/types.h" <<'H'
#ifndef EXEC_TYPES_H
#define EXEC_TYPES_H
#include <stdint.h>
typedef uint8_t UBYTE;
typedef uint16_t UWORD;
typedef int16_t WORD;
typedef uint32_t ULONG;
typedef int32_t LONG;
typedef uintptr_t IPTR;
typedef void *APTR;
typedef char *STRPTR;
typedef short BOOL;
#define TRUE 1
#define FALSE 0
#endif
H
cat > "$tmpdir/utility/tagitem.h" <<'H'
#ifndef UTILITY_TAGITEM_H
#define UTILITY_TAGITEM_H
struct TagItem { ULONG ti_Tag; IPTR ti_Data; };
#define TAG_DONE 0UL
#define TAG_IGNORE 1UL
#define TAG_MORE 2UL
#define TAG_SKIP 3UL
#define TAG_USER 0x80000000UL
#endif
H
cp "$include_dir/devices/sana2wireless.h" "$tmpdir/devices/"

cc -std=c99 -Wall -Wextra -Werror -Wno-unused-function -I "$tmpdir" \
    -I "$network_dir" \
    "$test_dir/association_options_test.c" -o "$tmpdir/association_options_test"
"$tmpdir/association_options_test"
