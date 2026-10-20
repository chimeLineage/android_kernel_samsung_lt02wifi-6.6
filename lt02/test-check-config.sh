#!/bin/bash
# Host test of lt02/check-config.py: a honoured fragment passes, a dropped
# option, a changed value and a set "is not set" each fail.
set -u
K=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d "$K/lt02/.test.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
C="python3 $K/lt02/check-config.py"
falhas=0
expect() { # expect <rc> <name> <fragment text>
    printf '%s\n' "$3" > "$T/frag"
    $C "$T/config" "$T/frag" > "$T/out" 2>&1
    rc=$?
    if [ "$rc" = "$1" ]; then echo "ok   $2"; else echo "FAIL $2 (rc $rc, want $1)"; cat "$T/out"; falhas=$((falhas + 1)); fi
}
cat > "$T/config" <<'EOF'
CONFIG_A=y
CONFIG_B="text"
CONFIG_N=n
# CONFIG_C is not set
EOF
expect 0 "honoured fragment" $'CONFIG_A=y\nCONFIG_B="text"\n# CONFIG_C is not set\n# CONFIG_D is not set\n# CONFIG_N is not set'
expect 1 "dropped option" 'CONFIG_D=y'
expect 1 "changed value" 'CONFIG_B="other"'
expect 1 "unset wanted, set found" '# CONFIG_A is not set'
expect 1 "y wanted, m found" $'CONFIG_A=m'
[ $falhas = 0 ] && echo "check-config: PASSED" || { echo "check-config: $falhas failure(s)"; exit 1; }
