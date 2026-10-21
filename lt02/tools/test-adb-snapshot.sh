#!/bin/bash
# Gate test of lt02/tools/adb-snapshot.sh with a fake adb: it waits for the
# device state, saves every file of a round, stops when the tablet leaves the
# device state, and gives up (exit 3) when the device state never comes.
# usage: lt02/tools/test-adb-snapshot.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
S=$K/lt02/tools/adb-snapshot.sh
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
ok() { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

# The fake answers get-state from a script of states, one per call: the wait
# takes the 3rd, rounds 1 to 3 the next three, round 4 sees recovery
cat > "$T/adb" <<'EOF'
#!/bin/bash
shift 2
if [ "$1" = get-state ]; then
    n=$(cat "$ESTADOS.n" 2>/dev/null || echo 0); n=$((n + 1)); echo $n > "$ESTADOS.n"
    linha=$(sed -n "${n}p" "$ESTADOS"); [ -n "$linha" ] || linha=$(tail -1 "$ESTADOS")
    [ "$linha" = nada ] && exit 1
    echo "$linha"
else
    echo "saida de $*"
fi
EOF
chmod +x "$T/adb"

printf '%s\n' nada recovery device device device device recovery > "$T/e1"
ESTADOS=$T/e1 ADB=$T/adb INTERVAL=0 ROUNDS=5 WAIT_S=30 bash "$S" "$T/o1" > /dev/null; rc=$?
n=$(ls "$T/o1" | grep -c '^adb-1-')
[ $rc = 0 ] && [ "$n" = 7 ] && grep -q "saida de logcat -d -b all" "$T/o1/adb-1-logcat.txt" \
    && ok "espera o device, salva os 7 arquivos da rodada" || falha "rodada 1: rc=$rc arquivos=$n"
grep -q "left the device state" "$T/o1/adb-snapshot.log" && [ ! -e "$T/o1/adb-5-getprop.txt" ] \
    && ok "para quando o tablet sai do device" || falha "nao parou: $(cat "$T/o1/adb-snapshot.log")"

printf '%s\n' recovery > "$T/e2"
ESTADOS=$T/e2 ADB=$T/adb WAIT_S=4 bash "$S" "$T/o2" > /dev/null; rc=$?
[ $rc = 3 ] && grep -q "never in device state" "$T/o2/adb-snapshot.log" \
    && ok "desiste com exit 3 sem o device" || falha "sem device: rc=$rc"

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }
