#!/bin/bash
# Gate test of lt02/tools/consumo_resumo.py on made-up logs of consumo-sem-usb.sh: three
# phases sum up to the right mean current, power and frequency share, with one CSV line
# each and the header once; a logger that never saw the cable go, one that did not
# finish, and one whose samples show USB back are refused (the last one still prints the
# samples before the replug). <1 s.
set -euo pipefail
AQUI=$(cd "$(dirname "$0")" && pwd)
R=$AQUI/consumo_resumo.py
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falha() { echo "FAILED: $*" >&2; exit 1; }

cat > "$T/ok.txt" <<'EOF'
inicio 100.00
fase ondemand 130.00
a ondemand -300000 4000000 312000 0
a ondemand -500000 4000000 312000 0
fase performance 140.00
a performance -600000 4000000 1205000 0
a performance -600000 4000000 1205000 0
fase ondemand 150.00
a ondemand -400000 4000000 312000 0
a ondemand -400000 4000000 1205000 0
fim ok 160.00
EOF
python3 -I "$R" "$T/ok.txt" 6.6-test "$T/c.csv" > "$T/out" || falha "healthy log refused: $(cat "$T/out")"
grep -q '^phase 1 ondemand: 2 samples, -400.0 mA, -1600 mW, 312 MHz 100%$' "$T/out" || falha "phase 1: $(cat "$T/out")"
grep -q '^phase 2 performance: 2 samples, -600.0 mA, -2400 mW, 1205 MHz 100%$' "$T/out" || falha "phase 2: $(cat "$T/out")"
grep -q '^phase 3 ondemand: 2 samples, -400.0 mA, -1600 mW, 312 MHz 50%, 1205 MHz 50%$' "$T/out" || falha "phase 3: $(cat "$T/out")"
[ "$(grep -c '^data,' "$T/c.csv")" = 1 ] && [ "$(grep -c ',6.6-test,' "$T/c.csv")" = 3 ] || falha "csv: $(cat "$T/c.csv")"
python3 -I "$R" "$T/ok.txt" 6.6-test "$T/c.csv" > /dev/null
[ "$(grep -c '^data,' "$T/c.csv")" = 1 ] || falha "header written twice"

printf 'inicio 1.00\nfim sem-unplug\n' > "$T/sem.txt"
if python3 -I "$R" "$T/sem.txt" x "$T/c2.csv" > "$T/out2" 2>&1; then falha "no unplug passed"; fi
grep -q 'the cable never went out' "$T/out2" || falha "no unplug: $(cat "$T/out2")"

head -5 "$T/ok.txt" > "$T/meio.txt"
if python3 -I "$R" "$T/meio.txt" x "$T/c3.csv" > "$T/out3" 2>&1; then falha "unfinished log passed"; fi
grep -q 'did not finish' "$T/out3" || falha "unfinished: $(cat "$T/out3")"

sed 's/^a performance -600000 4000000 1205000 0$/a performance 900000 4200000 1205000 1/' "$T/ok.txt" > "$T/volta.txt"
if python3 -I "$R" "$T/volta.txt" x "$T/c4.csv" > "$T/out4" 2>&1; then falha "USB back passed"; fi
grep -q 'USB came back' "$T/out4" || falha "USB back: $(cat "$T/out4")"
grep -q '^phase 1 ondemand: 2 samples' "$T/out4" || falha "USB back lost the samples before it: $(cat "$T/out4")"
grep -q 'phase 2' "$T/out4" && falha "USB back counted samples after the replug"
echo "test-consumo-resumo: ok"
