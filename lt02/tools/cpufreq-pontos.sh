#!/bin/bash
# Measures each cpufreq operating point of the SM-T210 on the 6.6: puts the
# policy on the userspace governor at the point, reads the clock registers back
# (lt02/tools/regread on the tablet, decoded by lt02/tools/clocks-soc.py), times
# an md5 of 64 MiB three times (median) and a "sleep 5" (the private timers count
# PERIPHCLK, core/8: a TWD left at the old rate would stretch or cut the sleep by
# the ratio of the two points, up to 4x), then puts the governor back. Times come
# from /proc/uptime read by the shell's own read (10 ms steps, no exec of its own):
# the 32-bit mksh arithmetic wraps a date +%s%N difference past 2.147 s. One CSV line per point, appended to
# ~/Arquivo/Android/lt02wifi/logs/medidas/cpufreq-pontos.csv with the kernel
# release. Needs adb root and /data/local/tmp/regread on the tablet.
#
# Exits 1 when a point's core clock read from the registers is not the point's
# frequency, its L1/L2 SRAM timing (CIU 0xc8/0xcc) is not the vendor's for it
# (cpu_rtcwtc_ax, acpuclock-pxa988.c:697), or the sleep is not within 250 ms
# above its length (the fork and exec of sleep itself cost up to about 100 ms
# at 312 MHz).
#
# usage: lt02/tools/cpufreq-pontos.sh [serial]   (default 4100dca096e1a000)
#   env: DORME  seconds of the sleep (default 5; the bounds follow it)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
S=${1:-4100dca096e1a000}
DORME=${DORME:-5}
case "$DORME" in ''|*[!0-9]*) echo "DORME is not a number of seconds: $DORME"; exit 2 ;; esac
A=(adb -s "$S")
CSV=${CSV:-$HOME/Arquivo/Android/lt02wifi/logs/medidas/cpufreq-pontos.csv}
P=/sys/devices/system/cpu/cpu0/cpufreq
REGS="0xd428280c 0xd42828c4 0xd4050034 0xd4090104 0xd405001c 0xd4090108"
SRAM="0xd4282cc8 0xd4282ccc"
# cpu_rtcwtc_ax: up to 800 MHz, up to 1066, above
sram_de() { if [ "$1" -le 800000 ]; then echo "0x88888888 0x00008444"
            elif [ "$1" -le 1066000 ]; then echo "0x99999999 0x00009555"
            else echo "0xaaaaaaaa 0x0000a555"; fi; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
sh_t() { "${A[@]}" shell "$1" | tr -d '\r'; }
# uptime in ms on the tablet, through the shell's read: "123.45" -> 123450 (the 1 in
# front keeps "08" from reading as octal)
UP='up() { read u r < /proc/uptime; echo $(( ${u%.*} * 1000 + (1${u#*.} - 100) * 10 )); }'

[ "$(sh_t "id -u")" = 0 ] || { echo "adb is not root on $S"; exit 2; }
pontos=$(sh_t "cat $P/scaling_available_frequencies")
[ -n "$pontos" ] || { echo "no cpufreq policy on $S"; exit 2; }
gov=$(sh_t "cat $P/scaling_governor")
rel=$(sh_t "uname -r")
mkdir -p "$(dirname "$CSV")"
[ -s "$CSV" ] || echo "data,kernel,ponto_khz,core_mhz_regs,md5_64mib_ms,sleep_s,sleep_ms" > "$CSV"
falhas=0
for f in $pontos; do
    sh_t "echo userspace > $P/scaling_governor; echo $f > $P/scaling_setspeed"
    agora=$(sh_t "cat $P/scaling_cur_freq")
    [ "$agora" = "$f" ] || { echo "$f: the policy says $agora"; falhas=$((falhas + 1)); }
    sh_t "/data/local/tmp/regread $REGS" > "$T/regs.txt"
    core=$(python3 -I "$K/lt02/tools/clocks-soc.py" "$T/regs.txt" | awk '$1 == "core" {print $2}')
    md5=$(sh_t "$UP"'; for i in 1 2 3; do a=$(up); dd if=/dev/zero bs=1048576 count=64 2>/dev/null | md5sum >/dev/null; b=$(up); echo $((b - a)); done' | sort -n | sed -n 2p)
    dorme=$(sh_t "$UP; a=\$(up); sleep $DORME; b=\$(up); echo \$((b - a))")
    echo "$(date '+%F %T'),$rel,$f,$core,$md5,$DORME,$dorme" | tee -a "$CSV"
    [ "$core" = "$((f / 1000))" ] || { echo "$f: the registers say core $core MHz"; falhas=$((falhas + 1)); }
    sram=$(sh_t "/data/local/tmp/regread $SRAM" | awk '{printf "%s%s", s, $2; s=" "}')
    [ "$sram" = "$(sram_de "$f")" ] || { echo "$f: SRAM timing $sram, the vendor's is $(sram_de "$f")"; falhas=$((falhas + 1)); }
    [ "$dorme" -ge $((DORME * 1000)) ] && [ "$dorme" -le $((DORME * 1000 + 250)) ] \
        || { echo "$f: sleep $DORME took $dorme ms"; falhas=$((falhas + 1)); }
done
sh_t "echo $gov > $P/scaling_governor"
echo "governor back to $(sh_t "cat $P/scaling_governor"); $falhas failure(s)"
[ $falhas = 0 ]
