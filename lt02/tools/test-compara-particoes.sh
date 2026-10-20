#!/bin/bash
# Gate test of lt02/tools/compara-particoes.py: a fake 3.4 view (the format of
# boot66/emmc-34-twrp.txt: /proc/partitions in 1 KiB blocks and by-name links)
# against fake 6.6 logs: all equal passes; a size, a name and a missing
# partition each fail and are named; a log without part lines fails.
# usage: lt02/tools/test-compara-particoes.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
CMP="python3 -I $K/lt02/tools/compara-particoes.py"
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

cat > "$T/34.txt" <<'EOF'
major minor  #blocks  name

 179        0    7634944 mmcblk0
 179        1       1024 mmcblk0p1
 179        9      12288 mmcblk0p9
 179       14    1472512 mmcblk0p14
 179       24       2048 mmcblk0boot0
 179       73   33504256 mmcblk1p1
lrwxrwxrwx    1 root     root            20 Jan  4 02:37 KERNEL -> /dev/block/mmcblk0p9
lrwxrwxrwx    1 root     root            20 Jan  4 02:37 MRD -> /dev/block/mmcblk0p1
lrwxrwxrwx    1 root     root            21 Jan  4 02:37 SYSTEM -> /dev/block/mmcblk0p14
EOF
printf '%s\n' '[ 1.0] lt02-d7: part 1 MRD 2048' '[ 1.0] lt02-d7: part 9 KERNEL 24576' \
    '[ 1.0] lt02-d7: part 14 SYSTEM 2945024' '[ 1.0] lt02-d7: 3 partitions' > "$T/igual"
$CMP "$T/34.txt" "$T/igual" > "$T/out" 2>&1 && grep -q '^3 partitions on both sides, 0 differences' "$T/out" \
    && ok "iguais (o cartao SD mmcblk1 e o boot0 ficam de fora)" || falha "iguais: $(cat "$T/out")"

sed 's/KERNEL 24576/KERNEL 24574/' "$T/igual" > "$T/tam"
$CMP "$T/34.txt" "$T/tam" > "$T/out" 2>&1 && falha "tamanho diferente passou" \
    || { grep -q 'ERROR p9: size' "$T/out" && ok "tamanho diferente: exit 1" || falha "tamanho: $(cat "$T/out")"; }

sed 's/SYSTEM 2945024/APP 2945024/' "$T/igual" > "$T/nome"
$CMP "$T/34.txt" "$T/nome" > "$T/out" 2>&1 && falha "nome diferente passou" \
    || { grep -q 'ERROR p14: name' "$T/out" && ok "nome diferente: exit 1" || falha "nome: $(cat "$T/out")"; }

grep -v 'part 9 ' "$T/igual" > "$T/falta"
$CMP "$T/34.txt" "$T/falta" > "$T/out" 2>&1 && falha "particao faltando passou" \
    || { grep -q 'ERROR p9: only on 3.4' "$T/out" && ok "particao so no 3.4: exit 1" || falha "falta: $(cat "$T/out")"; }

echo '[ 1.0] lt02-d7: no mmcblk0 after 10 s' > "$T/vazio"
$CMP "$T/34.txt" "$T/vazio" > "$T/out" 2>&1 && falha "log sem particoes passou" \
    || { grep -q 'no lt02-dN part lines' "$T/out" && ok "log sem particoes: exit 1" || falha "vazio: $(cat "$T/out")"; }

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }
