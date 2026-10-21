#!/bin/bash
# Snapshots of a running Android on the SM-T210 over adb, for the U1 runs that
# ciclos.sh drives: waits for the tablet in adb "device" state (the 17.1 on the
# 6.6 with its configfs adb), then every INTERVAL seconds saves, into
# <out dir>/adb-<round>-<what>.txt, getprop, dmesg, logcat of every buffer,
# ps, mounts, meminfo and the configfs gadget. Stops after ROUNDS rounds or
# when the tablet leaves the device state (the boot deadline reset it), and
# says which. Every adb call has a timeout: a hung adbd costs a round, not
# the run. Never restarts the adb server.
#
# usage: lt02/tools/adb-snapshot.sh <out dir>
# env:   SERIAL    (default 4100dca096e1a000)
#        WAIT_S    seconds to wait for the device state (default 900)
#        INTERVAL  seconds between rounds (default 60)
#        ROUNDS    (default 8)
#        ADB       the adb binary (default adb; the test passes a fake)
set -u
OUT=${1:?usage: lt02/tools/adb-snapshot.sh <out dir>}
SERIAL=${SERIAL:-4100dca096e1a000}
WAIT_S=${WAIT_S:-900}
INTERVAL=${INTERVAL:-60}
ROUNDS=${ROUNDS:-8}
ADB=${ADB:-adb}
A=("$ADB" -s "$SERIAL")
mkdir -p "$OUT"
nota() { echo "$(date '+%F %T') $*" | tee -a "$OUT/adb-snapshot.log"; }
estado() { timeout 10 "${A[@]}" get-state 2>/dev/null || true; }

fim=$((SECONDS + WAIT_S))
until [ "$(estado)" = device ]; do
    [ $SECONDS -lt $fim ] || { nota "never in device state in $WAIT_S s"; exit 3; }
    sleep 3
done
nota "device state after $((WAIT_S - (fim - SECONDS))) s"
for r in $(seq "$ROUNDS"); do
    [ "$(estado)" = device ] || { nota "round $r: left the device state"; exit 0; }
    for what in getprop dmesg logcat ps mounts meminfo gadget; do
        case $what in
            getprop) cmd=(shell getprop) ;;
            dmesg)   cmd=(shell dmesg) ;;
            logcat)  cmd=(logcat -d -b all -v threadtime) ;;
            ps)      cmd=(shell ps -A -o PID,PPID,STAT,RSS,NAME) ;;
            mounts)  cmd=(shell cat /proc/mounts) ;;
            meminfo) cmd=(shell cat /proc/meminfo) ;;
            gadget)  cmd=(shell 'ls -lR /config/usb_gadget/g1 2>&1; cat /sys/class/udc/*/state 2>&1') ;;
        esac
        timeout 60 "${A[@]}" "${cmd[@]}" > "$OUT/adb-$r-$what.txt" 2>&1 \
            || echo "(adb ${cmd[*]} exit $?)" >> "$OUT/adb-$r-$what.txt"
    done
    nota "round $r saved"
    [ "$r" = "$ROUNDS" ] || sleep "$INTERVAL"
done
nota "done: $ROUNDS rounds"
