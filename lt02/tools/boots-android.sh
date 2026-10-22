#!/bin/bash
# Boots the SM-T210's installed 6.6 into Android N times in a row and counts
# the boots that complete. Each cycle reboots from Android and waits for
# sys.boot_completed; a boot that ends in TWRP instead (the boot guard after a
# reset or a freeze, or Android's own reboot into the recovery) is a failure,
# and its log, /proc/last_kmsg in TWRP, goes to <out>/falha-<n>.txt before
# anything boots again. TWRP leaves PARAM's valid_boot at 0 after a recovery
# request, so the next boot would be TWRP again: limpa-param puts it back
# (logged in PROGRESSO-aogo.md, as ambiente/instalar.sh does). After a good boot
# it waits for the 17.1's bootwatch to see it complete, as anyone who does not
# reboot within its polling period would. One CSV line a
# cycle in <out>/boots.csv, progress with an ETA in <out>/progress.log.
#
# Stops (exit 3) when the tablet answers neither as Android nor as TWRP in
# time: that needs the keys.
#
# usage: lt02/tools/boots-android.sh <out dir> <N> [serial]   (default 4100dca096e1a000)
#   env: ESPERA_S  seconds a boot may take to complete or fail (default 600)
set -u
O=${1:?usage: lt02/tools/boots-android.sh <out dir> <N> [serial]}
N=${2:?usage: lt02/tools/boots-android.sh <out dir> <N> [serial]}
S=${3:-4100dca096e1a000}
ESPERA_S=${ESPERA_S:-600}
L=$HOME/Arquivo/Android/lt02wifi
A=(adb -s "$S")
case "$N" in ''|*[!0-9]*) echo "N is not a number: $N"; exit 2 ;; esac
mkdir -p "$O"
CSV=$O/boots.csv
[ -f "$CSV" ] || echo "ciclo,inicio,kernel,resultado,segundos" > "$CSV"
PROG=$O/progress.log
nota() { echo "$(date '+%F %T') $*" | tee -a "$PROG"; }
estado() { adb devices | awk -v s="$S" '$1 == s {print $2}'; }
sh_t() { "${A[@]}" shell "$1" 2>/dev/null | tr -d '\r'; }

[ "$(estado)" = device ] || { echo "the tablet is not in Android ($(estado))"; exit 2; }
ok=0; falhas=0; t0=$SECONDS
for n in $(seq 1 "$N"); do
    inicio=$(date '+%F %T'); a=$SECONDS
    "${A[@]}" reboot
    sleep 10
    resultado=
    while [ $((SECONDS - a)) -lt "$ESPERA_S" ]; do
        case "$(estado)" in
            device) [ "$(sh_t 'getprop sys.boot_completed')" = 1 ] && { resultado=ok; break; } ;;
            recovery) resultado=falha; break ;;
        esac
        sleep 2
    done
    [ -n "$resultado" ] || { nota "cycle $n: neither Android nor TWRP after $ESPERA_S s ($(estado)), stopping"; exit 3; }
    seg=$((SECONDS - a))
    if [ $resultado = ok ]; then
        kernel=$(sh_t 'uname -v' | awk '{print $1}')
        ok=$((ok + 1))
        # the 17.1's bootwatch counts a boot as unfinished until it has seen it complete, and
        # sends the third unfinished one in a row to the recovery: let it see this one
        c=$SECONDS
        while [ "$(sh_t 'getprop init.svc.bootwatch')" = running ]; do
            [ $((SECONDS - c)) -lt 60 ] || { nota "cycle $n: bootwatch still running 60 s after the boot completed"; break; }
            sleep 1
        done
    else
        kernel=twrp
        falhas=$((falhas + 1))
        sh_t 'cat /proc/last_kmsg' > "$O/falha-$n.txt"
        # limpa-param lives in /data, which TWRP mounts after its adbd answers
        c=$SECONDS
        until [ "$(sh_t 'grep -q " /data " /proc/mounts && echo pronto')" = pronto ]; do
            [ $((SECONDS - c)) -lt 120 ] || { nota "cycle $n: TWRP did not mount /data, stopping"; exit 3; }
            sleep 2
        done
        vb=$(sh_t '/data/local/tmp/limpa-param -n' | sed -n 's/valid_boot antes=//p')
        if [ "$vb" = 0 ]; then
            saida=$(sh_t /data/local/tmp/limpa-param | tr '\n' ' ')
            echo "$(date '+%m-%d %H:%M') ESCRITA PARAM (se 0): limpa-param, boots-android ciclo $n: $saida" >> "$L/PROGRESSO-aogo.md"
        elif [ "$vb" != 1 ]; then
            nota "cycle $n: valid_boot reads '$vb', stopping"; exit 3
        fi
        nota "cycle $n: failed into TWRP after ${seg} s, log in $O/falha-$n.txt ($(wc -c < "$O/falha-$n.txt") bytes)"
        "${A[@]}" reboot
        sleep 10
        b=$SECONDS
        until [ "$(estado)" = device ] && [ "$(sh_t 'getprop sys.boot_completed')" = 1 ]; do
            [ $((SECONDS - b)) -lt "$ESPERA_S" ] || { nota "cycle $n: no Android after the failure, stopping"; exit 3; }
            sleep 2
        done
    fi
    echo "$n,$inicio,$kernel,$resultado,$seg" >> "$CSV"
    feito=$((SECONDS - t0))
    nota "cycle $n/$N: $resultado in ${seg} s; $ok ok, $falhas failed; $((n * 100 / N))%, ETA $(( (N - n) * feito / n )) s"
done
echo "$ok of $N boots completed, $falhas failed"
[ $falhas = 0 ]
