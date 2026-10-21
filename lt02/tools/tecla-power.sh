#!/bin/bash
# Times the power key on a booted U1, N cycles of screen off then on, from
# `input keyevent 26`: it enters the framework where the real key does
# (interceptKeyBeforeQueueing), so the kernel's part (onkey IRQ to the
# framework, ~15 ms on 21/10) is not in the numbers. 4 s between presses, so
# the screen off finishes before the next. Keep the USB in: the android_usb
# wakeup source holds the suspend off, and adb stays up.
# Saves the logcat in ~/Arquivo/Android/lt02wifi/logs/medidas/<date>-<label>-tecla/
# and appends the cycles, labelled, to logs/medidas/tecla-power.csv
# (columns in lt02/tools/tecla-power.py).
# usage: lt02/tools/tecla-power.sh <label> [N] [serial]
set -u
T=$(cd "$(dirname "$0")" && pwd)
ROT=${1:?usage: lt02/tools/tecla-power.sh <label> [N] [serial]}
N=${2:-5}
S=${3:-4100dca096e1a000}
case "$N" in ''|*[!0-9]*) echo "N is not a number: $N"; exit 2 ;; esac
M=$HOME/Arquivo/Android/lt02wifi/logs/medidas
D=$M/$(date +%Y%m%d-%H%M%S)-$ROT-tecla
mkdir -p "$D"

acordado() { adb -s "$S" shell dumpsys power | grep -q 'mWakefulness=Awake'; }
acordado || { adb -s "$S" shell input keyevent 26; sleep 4; }
acordado || { echo "the screen did not come on"; exit 1; }
adb -s "$S" logcat -b all -c
for i in $(seq "$N"); do
    adb -s "$S" shell input keyevent 26; sleep 4
    adb -s "$S" shell input keyevent 26; sleep 4
done
adb -s "$S" logcat -d -v threadtime -b main,system,events > "$D/logcat.txt"
python3 "$T/tecla-power.py" "$D/logcat.txt" > "$D/ciclos.csv"
rc=$?
cat "$D/ciclos.csv"
[ -f "$M/tecla-power.csv" ] || echo "rotulo,$(head -1 "$D/ciclos.csv")" > "$M/tecla-power.csv"
tail -n +2 "$D/ciclos.csv" | sed "s/^/$ROT,/" >> "$M/tecla-power.csv"
echo "log: $D"
exit $rc
