#!/bin/bash
# Gate test of the D4 register comparison, offline: the C side (regs-d4.h
# expanded by the same macros as init-d4.c, built for the host) and the shell
# side (lt02/tools/regs-twrp.sh --list) give the same names and addresses; the
# shell side refuses an entry out of format; lt02/tools/compara-regs.py finds
# a changed value with the right bits, and fails on a register missing from one
# side, on a 6.6 line that could not map, and on a line out of format, for
# the dump of any stage (lt02-d4:, lt02-d5:, ...).
# usage: lt02/tools/test-regs.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

# The C side: the regs[] of init-d4.c and the naming of its dump()
cat > "$T/lista.c" <<'EOF'
#include <stdio.h>
struct reg { const char *name; unsigned long addr, size; };
#define R(n, a)		{ n, a, 4 },
#define B(n, a, s)	{ n, a, s },
static const struct reg regs[] = {
#include "regs-d4.h"
};
int main(void)
{
	unsigned long i, off;

	for (i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		for (off = 0; off < regs[i].size; off += 4) {
			if (regs[i].size != 4)
				printf("%s+%03lx 0x%08lx\n", regs[i].name, off, regs[i].addr + off);
			else
				printf("%s 0x%08lx\n", regs[i].name, regs[i].addr);
		}
	return 0;
}
EOF
cc -I"$K/lt02/initramfs" -o "$T/lista" "$T/lista.c" || { echo "FALHA lista.c"; exit 1; }
"$T/lista" > "$T/c.txt"
bash "$K/lt02/tools/regs-twrp.sh" --list > "$T/sh.txt" 2> "$T/err"
if [ -s "$T/c.txt" ] && cmp -s "$T/c.txt" "$T/sh.txt"; then
    ok "C e shell expandem regs-d4.h igual ($(wc -l < "$T/c.txt") registradores)"
else
    falha "C e shell divergem: $(diff "$T/c.txt" "$T/sh.txt" | head -5) $(cat "$T/err")"
fi

{ cat "$K/lt02/initramfs/regs-d4.h"; echo 'R("TORTO",0xd4050000)'; } > "$T/torto.h"
bash "$K/lt02/tools/regs-twrp.sh" --list "$T/torto.h" > /dev/null 2> "$T/err" \
    && falha "entrada fora do formato passou" \
    || { grep -q 'out of format' "$T/err" && ok "entrada fora do formato recusada" || falha "torto: $(cat "$T/err")"; }

# compara-regs.py on a fake 3.4 dump and a fake last_kmsg built from the list
awk '{printf "reg %s %s 0x%08x\n", $1, $2, NR}' "$T/sh.txt" > "$T/34.txt"
awk '{printf "[%5d.000000] lt02-d%d: reg %s %s 0x%08x\n", NR, 4 + NR % 2, $1, $2, NR}' "$T/sh.txt" > "$T/66.txt"
CMP="python3 -I $K/lt02/tools/compara-regs.py"
$CMP "$T/34.txt" "$T/66.txt" > "$T/out" 2>&1 && grep -q '^0 of ' "$T/out" \
    && ok "iguais: 0 diferem, exit 0" || falha "iguais: $(tail -3 "$T/out")"

sed 's/\(lt02-d[45]\): reg L2C_AUX_CTRL \(0x[0-9a-f]*\) 0x[0-9a-f]*/\1: reg L2C_AUX_CTRL \2 0x36850000/' "$T/66.txt" > "$T/66b.txt"
sed 's/^reg L2C_AUX_CTRL \(0x[0-9a-f]*\) 0x[0-9a-f]*/reg L2C_AUX_CTRL \1 0x32c50000/' "$T/34.txt" > "$T/34b.txt"
$CMP "$T/34b.txt" "$T/66b.txt" --diff > "$T/out" 2>&1
if [ $? = 0 ] && grep -q '^L2C_AUX_CTRL .* 0x32c50000 0x36850000 0x04400000$' "$T/out" \
    && grep -q '^1 of ' "$T/out" && [ "$(wc -l < "$T/out")" = 3 ]; then
    ok "valor mudado: bits 0x04400000, so ele com --diff"
else
    falha "valor mudado: $(cat "$T/out")"
fi

grep -v 'DMCU_SMR+004' "$T/66.txt" > "$T/66c.txt"
$CMP "$T/34.txt" "$T/66c.txt" > "$T/out" 2>&1 && falha "registrador faltando passou" \
    || { grep -q 'DMCU_SMR+004: only on 3.4' "$T/out" && ok "registrador faltando no 6.6: exit 1" || falha "faltando: $(tail -2 "$T/out")"; }

sed 's/\(lt02-d[45]\): reg SCU_CTRL \(0x[0-9a-f]*\) .*/\1: reg SCU_CTRL \2 mmap2 failed/' "$T/66.txt" > "$T/66d.txt"
$CMP "$T/34.txt" "$T/66d.txt" > "$T/out" 2>&1 && falha "mmap2 failed passou" \
    || { grep -q 'SCU_CTRL at 0xd1dfe000: mmap2 failed' "$T/out" && ok "mmap2 failed no 6.6: exit 1" || falha "mmap2: $(tail -2 "$T/out")"; }

sed 's/\(lt02-d[45]\): reg MPMU_APCR \(0x[0-9a-f]*\) 0x/\1: reg MPMU_APCR \2 /' "$T/66.txt" > "$T/66e.txt"
$CMP "$T/34.txt" "$T/66e.txt" > "$T/out" 2>&1 && falha "linha torta passou" \
    || { grep -q 'out of format' "$T/out" && ok "linha fora do formato: exit 1" || falha "torta: $(tail -2 "$T/out")"; }

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }
