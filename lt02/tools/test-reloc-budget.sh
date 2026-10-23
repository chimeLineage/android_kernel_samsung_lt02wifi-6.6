#!/bin/bash
# Gate test of lt02/tools/reloc_budget.py with the three U1 kernels of 2026-10-23, as files of their
# real sizes (Image, zImage, appended DTB): u1-77f2b62d8048 booted, u1-655b2be2b406-dirty did not in gzip
# (ramdisk overwritten) nor in XZ (relocated DTB inside the initrd window). Plus a wrong argument count.
# usage: lt02/tools/test-reloc-budget.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
R=$K/lt02/tools/reloc_budget.py
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
arq() { truncate -s "$2" "$T/$1"; }
confere() {  # confere <name> <expected exit> <Image> <zImage> <dtb>
    arq i "$3"; arq z "$4"; arq d "$5"
    out=$(python3 -I "$R" "$T/i" "$T/z" "$T/d"); rc=$?
    if [ "$rc" = "$2" ]; then echo "ok    $1 ($out)"; else echo "FALHA $1: saida $rc, esperado $2 ($out)"; falhas=$((falhas + 1)); fi
}
confere "u1-77f2b62d8048 bootou"              0 12179248 5375864 11203
confere "Wi-Fi em gzip pisou no ramdisk"      1 13237932 6025912 11867
confere "Wi-Fi em XZ, DTB na janela do initrd" 1 13237932 4974720 11867
python3 -I "$R" "$T/i" "$T/z" > /dev/null 2>&1; [ $? = 2 ] && echo "ok    uso errado sai com 2" \
    || { echo "FALHA uso errado"; falhas=$((falhas + 1)); }
[ "$falhas" = 0 ] && echo "test-reloc-budget: ok" || { echo "test-reloc-budget: $falhas falhas"; exit 1; }
