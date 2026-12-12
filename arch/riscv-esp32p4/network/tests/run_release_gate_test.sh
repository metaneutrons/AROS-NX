#!/bin/sh
# Truth table of the WLAN association release gate.
set -eu

network_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir="$network_dir/tests"
tmpdir=$(mktemp -d "${TMPDIR:-/tmp}/release-gate.XXXXXX")
trap 'command rm -rf "$tmpdir"' EXIT HUP INT TERM

# host c6_verified c6_trust_boundary test_risk -> association
cases='
0 0 0 0 0
1 0 0 0 0
0 1 0 0 0
0 0 1 0 0
1 1 0 0 1
1 0 1 0 1
0 0 0 1 1
'

check() {
    cc -std=c99 -Wall -Wextra -Werror -pedantic -I "$network_dir" \
        -DP4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED="$1" \
        -DP4_WIFI_C6_PRIVACY_RECOVERY_VERIFIED="$2" \
        -DP4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY="$3" \
        -DP4_WIFI_ASSOCIATION_TEST_RISK_ACCEPTED="$4" \
        -DEXPECT_ASSOCIATION="$5" \
        "$test_dir/release_gate_test.c" -o "$tmpdir/gate" 2>"$tmpdir/err"
}

n=0
echo "$cases" | while read -r h v d r a; do
    [ -n "$h" ] || continue
    check "$h" "$v" "$d" "$r" "$a" || {
        cat "$tmpdir/err" >&2
        echo "FAIL gate case $h $v $d $r" >&2; exit 1; }
    # Counter-probe: the inverted expectation must not compile.
    if check "$h" "$v" "$d" "$r" "$((1 - a))"; then
        echo "FAIL counter-probe accepted case $h $v $d $r" >&2; exit 1
    fi
done
echo "release gate: all cases and counter-probes passed"
