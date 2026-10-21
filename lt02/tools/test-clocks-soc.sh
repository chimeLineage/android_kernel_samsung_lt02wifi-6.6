#!/bin/bash
# Gate test of lt02/tools/clocks-soc.py, offline: the six registers read on
# the 6.6 (U1 c200a58f1a71, 21/10, with lt02/tools/regread) decode to the
# rates the vendor 3.4 shows for the same values (core 1205 MHz on PLL3P,
# L2 602, DDR 533 and AXI 266 on PLL2P); the core falls back to PLL1 1248
# when PLL3CR bit 18 is clear; a missing register and a post divider outside
# the vendor's table are refused.
# usage: lt02/tools/test-clocks-soc.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }
C="python3 -I $K/lt02/tools/clocks-soc.py"

cat > "$T/u1.txt" <<'EOF'
0xd428280c 0x02fd8240
0xd42828c4 0x000000f4
0xd4050034 0x001bd800
0xd4090104 0x668b5228
0xd405001c 0x000c1163
0xd4090108 0x66825008
EOF
quer='core 1205 MHz (PLL3P)
l2 602 MHz (core)
ddr 533 MHz (PLL2P)
axi 266 MHz (PLL2P)'
[ "$($C "$T/u1.txt" 2>&1)" = "$quer" ] && ok "6.6 registers: core, L2, DDR, AXI" || falha "6.6 decode: $($C "$T/u1.txt" 2>&1)"

sed 's/0xd405001c 0x000c1163/0xd405001c 0x00081163/' "$T/u1.txt" > "$T/pll1.txt"
$C "$T/pll1.txt" 2>&1 | grep -qx 'core 1248 MHz (PLL1 1248)' && ok "PLL3 bit 18 clear: core on PLL1 1248" \
    || falha "PLL1 fallback: $($C "$T/pll1.txt" 2>&1 | head -1)"

grep -v 0xd42828c4 "$T/u1.txt" > "$T/falta.txt"
$C "$T/falta.txt" > "$T/err" 2>&1 && falha "missing register accepted" \
    || { grep -q "no value for pllsel" "$T/err" && ok "missing register refused" || falha "missing register message: $(cat "$T/err")"; }

sed 's/0xd4090104 0x668b5228/0xd4090104 0x668b5238/' "$T/u1.txt" > "$T/div.txt"
$C "$T/div.txt" > "$T/err" 2>&1 && falha "unknown post divider accepted" \
    || { grep -q "not in the vendor table" "$T/err" && ok "unknown post divider refused" || falha "post divider message: $(cat "$T/err")"; }

[ $falhas = 0 ] && echo "test-clocks-soc: all passed" || { echo "test-clocks-soc: $falhas failed"; exit 1; }
