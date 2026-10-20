#!/bin/bash
# Reads the registers of lt02/initramfs/regs-d4.h on the SM-T210 in TWRP, which
# runs the vendor 3.4 kernel: the values it programs, to compare with the ones
# stage D4 dumps on 6.6 (lt02/tools/compara-regs.py). Read only, through
# lt02/tools/regread.c (TWRP's busybox devmem cannot map addresses at or above
# 0x80000000), built here with the clang of lt02/build.sh and pushed to the
# tablet's /tmp; prints the lines in the D4 format, "reg NAME ADDRESS VALUE".
# usage: lt02/tools/regs-twrp.sh [regs.h] > dump.txt      (adb, TWRP running)
#        lt02/tools/regs-twrp.sh --list [regs.h]           the addresses only, no adb
# env:   CLANG_DIR  as in lt02/build.sh
#        OUT        where regread is built (default ../kernel-6.6-out/tools)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
LIST=0
[ "${1:-}" = --list ] && { LIST=1; shift; }
REGS=${1:-$K/lt02/initramfs/regs-d4.h}

# One "NAME ADDRESS" line per 32-bit register, blocks expanded as NAME+OFFSET
LISTA=$(python3 -I - "$REGS" <<'PY'
import re, sys
n = 0
for linha in open(sys.argv[1]):
    m = re.fullmatch(r'R\("(\w+)", (0x[0-9a-f]{8})\)\n?', linha)
    if m:
        print(m.group(1), m.group(2)); n += 1; continue
    m = re.fullmatch(r'B\("(\w+)", (0x[0-9a-f]{8}), (0x[0-9a-f]+)\)\n?', linha)
    if m:
        base, size = int(m.group(2), 16), int(m.group(3), 16)
        if size % 4:
            sys.exit(f'{m.group(1)}: block size {size:#x} is not a multiple of 4')
        for off in range(0, size, 4):
            print(f'{m.group(1)}+{off:03x}', f'{base + off:#010x}'); n += 1
        continue
    if re.match(r'\s*[RB]\(', linha):
        sys.exit(f'{sys.argv[1]}: entry out of format: {linha.strip()}')
if not n:
    sys.exit(f'{sys.argv[1]}: no registers')
PY
)
if [ $LIST = 1 ]; then
    printf '%s\n' "$LISTA"
    exit 0
fi

CLANG_DIR=${CLANG_DIR:-$HOME/BuildDir/lineage-24/prebuilts/clang/host/linux-x86/clang-r547379/bin}
OUT=${OUT:-$(cd "$K/.." && pwd)/kernel-6.6-out/tools}
mkdir -p "$OUT"
"$CLANG_DIR/clang" --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding -fno-stack-protector \
    -fno-pic -nostdlib -static -fuse-ld=lld -Wl,-e,_start -Wall -Wextra -Werror \
    -o "$OUT/regread" "$K/lt02/tools/regread.c"

estado=$(adb get-state 2>/dev/null || true)
[ "$estado" = recovery ] || { echo "the tablet is not in TWRP (adb state: ${estado:-none})" >&2; exit 2; }
adb push "$OUT/regread" /tmp/regread > /dev/null
SAIDA=$(adb shell "chmod 755 /tmp/regread && /tmp/regread $(printf '%s\n' "$LISTA" | cut -d' ' -f2 | tr '\n' ' ')"' ; echo "rc=$?"' \
    | tr -d '\r')
python3 -I - "$LISTA" "$SAIDA" <<'PY'
import sys
lista, saida = sys.argv[1].splitlines(), sys.argv[2].splitlines()
if not saida or saida[-1] != 'rc=0':
    sys.exit('regread failed:\n' + '\n'.join(saida[-3:]))
saida.pop()
for i, (pedido, linha) in enumerate(zip(lista, saida)):
    nome, end = pedido.split()
    campos = linha.split()
    if len(campos) != 2 or campos[0] != end:
        sys.exit(f'line {i + 1}: {linha!r} does not answer {pedido!r}')
    print(f'reg {nome} {end} {campos[1]}')
if len(saida) != len(lista):
    sys.exit(f'{len(saida)} answers for {len(lista)} registers')
PY
