#!/bin/bash
# Battery drain of the SM-T210 at rest with the screen on, per cpufreq governor. With
# USB in, the charger feeds the system and the battery current says nothing, so the
# measuring runs on the tablet while the cable is out:
#
#   iniciar  leaves a logger on the tablet (setsid, survives adb going away) that
#            waits up to 15 min for USB to go, then runs three phases of FASE_S
#            seconds: ondemand, performance (1205 MHz fixed), ondemand again (the
#            two ondemand phases bracket the performance one, so the battery's own
#            voltage drop does not favour either), one sample of current_now,
#            voltage_now and the core frequency every 5 s, and puts ondemand back
#   ler      pulls the log once USB is back and prints, per phase, the mean
#            current and power and the time at each frequency; appends them to
#            ~/Arquivo/Android/lt02wifi/logs/medidas/consumo-sem-usb.csv
#
# The screen stays on by itself: 30 min of screen_off_timeout from the unplug, which
# counts as user activity. Needs adb root.
#
# usage: lt02/tools/consumo-sem-usb.sh iniciar|ler [serial]   (default 4100dca096e1a000)
#   env: FASE_S  seconds per phase (default 480)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
MODO=${1:?usage: consumo-sem-usb.sh iniciar|ler [serial]}
S=${2:-4100dca096e1a000}
FASE_S=${FASE_S:-480}
A=(adb -s "$S")
LOG=/data/local/tmp/consumo.txt
CSV=${CSV:-$HOME/Arquivo/Android/lt02wifi/logs/medidas/consumo-sem-usb.csv}
case "$FASE_S" in ''|*[!0-9]*) echo "FASE_S is not a number of seconds: $FASE_S"; exit 2 ;; esac

case $MODO in
iniciar)
    [ "$("${A[@]}" shell 'id -u' | tr -d '\r')" = 0 ] || { echo "adb is not root on $S"; exit 2; }
    "${A[@]}" shell "cat > /data/local/tmp/consumo.sh" <<EOF
B=/sys/class/power_supply
P=/sys/devices/system/cpu/cpu0/cpufreq
echo "inicio \$(cut -d' ' -f1 /proc/uptime)"
i=0
while [ "\$(cat \$B/smb347-usb/online)" = 1 ]; do
    i=\$((i + 1)); [ \$i -gt 180 ] && { echo "fim sem-unplug"; exit 0; }
    sleep 5
done
for g in ondemand performance ondemand; do
    echo \$g > \$P/scaling_governor
    echo "fase \$g \$(cut -d' ' -f1 /proc/uptime)"
    n=0
    while [ \$n -lt $((FASE_S / 5)) ]; do
        sleep 5
        echo "a \$g \$(cat \$B/battery/current_now) \$(cat \$B/battery/voltage_now) \$(cat \$P/scaling_cur_freq) \$(cat \$B/smb347-usb/online)"
        n=\$((n + 1))
    done
done
echo ondemand > \$P/scaling_governor
echo "fim ok \$(cut -d' ' -f1 /proc/uptime)"
EOF
    "${A[@]}" shell "rm -f $LOG; setsid nohup sh /data/local/tmp/consumo.sh > $LOG 2>&1 < /dev/null &"
    sleep 2
    "${A[@]}" shell "cat $LOG" | tr -d '\r' | grep -q '^inicio ' || { echo "the logger did not start"; exit 1; }
    echo "logger waiting for the cable to go (15 min); then $((3 * FASE_S / 60)) min of measuring"
    ;;
ler)
    T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
    "${A[@]}" pull "$LOG" "$T/consumo.txt" > /dev/null
    python3 -I "$K/lt02/tools/consumo_resumo.py" "$T/consumo.txt" "$("${A[@]}" shell 'uname -r' | tr -d '\r')" "$CSV"
    ;;
*) echo "unknown mode: $MODO (iniciar or ler)"; exit 2 ;;
esac
