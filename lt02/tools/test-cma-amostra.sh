#!/bin/bash
# Gate test of lt02/tools/cma-amostra.sh on fake debugfs and sysfs directories:
# the header, pages turned into kB (4 kB pages), the counters copied, one line
# per second for the seconds asked; a missing directory is an error and exit 1.
# usage: lt02/tools/test-cma-amostra.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() {  # confere <name> <got> <expected>
    if [ "$2" = "$3" ]; then echo "ok    $1"
    else echo "FALHA $1: got [$2], expected [$3]"; falhas=$((falhas + 1)); fi
}
mkdir -p "$T/dbg" "$T/sys"
echo 8192 > "$T/dbg/count"; echo 2252 > "$T/dbg/used"; echo 30376 > "$T/dbg/maxchunk"
echo 0 > "$T/dbg/order_per_bit"
echo 6851 > "$T/sys/alloc_pages_success"; echo 0 > "$T/sys/alloc_pages_fail"

CMA_DBG=$T/dbg CMA_SYS=$T/sys sh "$K/lt02/tools/cma-amostra.sh" "$T/out" 2; rc=$?
confere "exit 0" "$rc" "0"
confere "header" "$(head -1 "$T/out")" "time_s,used_kb,total_kb,maxchunk_kb,alloc_ok,alloc_fail"
confere "two samples" "$(tail -n +2 "$T/out" | wc -l)" "2"
confere "sample in kB" "$(tail -1 "$T/out" | cut -d, -f2-)" "9008,32768,121504,6851,0"

CMA_DBG=$T/nao CMA_SYS=$T/sys sh "$K/lt02/tools/cma-amostra.sh" "$T/out2" 1 2> "$T/err"; rc=$?
confere "missing debugfs is exit 1" "$rc $(cut -c1-24 "$T/err")" "1 no /sys/kernel/debug/cma"

[ $falhas = 0 ] && echo PASSED || { echo "FAILED: $falhas"; exit 1; }
