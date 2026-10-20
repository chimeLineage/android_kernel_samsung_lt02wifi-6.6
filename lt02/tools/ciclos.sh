#!/bin/bash
# Runs a bring-up stage on the SM-T210 N times in a row with nobody at the
# keys: installs the stage's zip through TWRP (ambiente/instalar.sh, which logs
# the KERNEL write in PROGRESSO-aogo.md), lets the 6.6 run, waits for the boot
# guard to bring the tablet back to TWRP (the init's reboot at 300 s, or the
# watchdog after a freeze), pulls /proc/last_kmsg into the stage's teste-K/ and
# sums it up with lt02/tools/resumo-ciclo.py into the stage's ciclos.csv.
# Progress, with the percent and an ETA from the cycles done, goes to
# ~/Arquivo/Android/lt02wifi/logs/ciclos-<stage>/progress.log.
#
# Stops (exit 3) when the tablet does not come back to TWRP in time (a boot loop
# or a hang the guard did not catch, which needs the keys), when instalar.sh
# did not write the KERNEL, or when a cycle pulls the same log as the one before
# (no run happened: cycle 2 of d6-ddecb259a56a, 20/10, started while TWRP's USB
# was still restarting and instalar.sh took its failure for a success).
#
# usage: lt02/tools/ciclos.sh <stage output dir> <N>
#   env: VOLTA_S  seconds to wait for TWRP after instalar.sh returns (default 300)
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
L=$HOME/Arquivo/Android/lt02wifi
E=${1:?usage: lt02/tools/ciclos.sh <stage output dir> <N>}
N=${2:?usage: lt02/tools/ciclos.sh <stage output dir> <N>}
VOLTA_S=${VOLTA_S:-300}
STAGE=$(basename "$E")
ZIP=$E/$STAGE.zip
[ -f "$ZIP" ] || { echo "no zip: $ZIP"; exit 2; }
case "$N" in ''|*[!0-9]*) echo "N is not a number: $N"; exit 2 ;; esac
P=$L/logs/ciclos-$STAGE
mkdir -p "$P"
PROG=$P/progress.log
CSV=$E/ciclos.csv
[ -f "$CSV" ] || echo "teste,inicio,volta_s,resultado,ultimo_t_ms,linhas,avisos,guarda" > "$CSV"
nota() { echo "$(date '+%F %T') $*" | tee -a "$PROG"; }
estado() { adb get-state 2>/dev/null || true; }
INICIO=$SECONDS
anterior=

espera_recovery() {  # espera_recovery <seconds>: 0 when TWRP answers, a line a minute meanwhile
    local fim=$((SECONDS + $1)) proxima=$((SECONDS + 60))
    while [ $SECONDS -lt $fim ]; do
        [ "$(estado)" = recovery ] && return 0
        if [ $SECONDS -ge $proxima ]; then
            nota "ciclo $i/$N: esperando o TWRP, $((fim - SECONDS)) s de prazo"
            proxima=$((SECONDS + 60))
        fi
        sleep 3
    done
    return 1
}

nota "== $STAGE, $N ciclos, zip $(sha256sum "$ZIP" | cut -c1-16)"
for i in $(seq "$N"); do
    espera_recovery 120 || { nota "BLOQUEADO: o tablet nao esta no TWRP antes do ciclo $i"; exit 3; }
    k=1; while [ -e "$E/teste-$k" ]; do k=$((k + 1)); done
    mkdir -p "$E/teste-$k"
    t0=$SECONDS; inicio=$(date '+%F %T')
    nota "ciclo $i/$N: instalando, teste-$k"
    echo "$(date '+%m-%d %H:%M') TESTE 6.6 $STAGE teste-$k (ciclos.sh, ciclo $i/$N)" >> "$L/PROGRESSO-aogo.md"
    bash "$L/ambiente/instalar.sh" "$ZIP" > "$E/teste-$k/instalar.log" 2>&1
    grep -q "ESCRITA KERNEL" "$E/teste-$k/instalar.log" \
        || { nota "BLOQUEADO: instalar.sh nao gravou a KERNEL (teste-$k/instalar.log)"; exit 3; }
    espera_recovery "$VOLTA_S" \
        || { nota "BLOQUEADO: nao voltou ao TWRP em $((SECONDS - t0)) s (ciclo $i, teste-$k)"; exit 3; }
    volta=$((SECONDS - t0))
    # TWRP's adbd always exits 0: the answer is in the output
    for _ in $(seq 40); do
        [ "$(adb shell 'test -r /proc/last_kmsg && echo SIM' 2>/dev/null | tr -d '\r')" = SIM ] && break
        sleep 3
    done
    adb shell cat /proc/last_kmsg > "$E/teste-$k/last_kmsg.txt" 2>&1
    soma=$(md5sum < "$E/teste-$k/last_kmsg.txt")
    [ "$soma" != "$anterior" ] \
        || { nota "BLOQUEADO: teste-$k trouxe o mesmo log do ciclo anterior, nenhuma rodada aconteceu"; exit 3; }
    anterior=$soma
    r=$(python3 -I "$K/lt02/tools/resumo-ciclo.py" "$E/teste-$k/last_kmsg.txt")
    echo "teste-$k,$inicio,$volta,$r" >> "$CSV"
    feito=$((SECONDS - INICIO)); media=$((feito / i))
    nota "ciclo $i/$N: $r, de volta em $volta s; $((100 * i / N))%, $media s por ciclo, faltam ~$(( (N - i) * media / 60 )) min"
done
nota "== fim: $(tail -n "$N" "$CSV" | cut -d, -f4 | sort | uniq -c | tr '\n' ' ')"
