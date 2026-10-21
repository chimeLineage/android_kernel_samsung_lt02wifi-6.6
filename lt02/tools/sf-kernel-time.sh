#!/bin/bash
# The SurfaceFlinger's user and kernel time while Settings scrolls: 6 swipes
# down and up (12 s), as in the 21/10 measurement that found the display
# copy (7.3 s of kernel time on the main thread). Prints the main thread's
# and the process's ticks (10 ms) and the frames SurfaceFlinger composed.
# Needs adb root on a booted U1.
# usage: lt02/tools/sf-kernel-time.sh [serial]
set -u
S=${1:-4100dca096e1a000}
adb -s "$S" shell '
SF=$(pidof surfaceflinger)
[ -n "$SF" ] || { echo "no surfaceflinger"; exit 1; }
tiques() { cut -d")" -f2 "$1" | cut -d" " -f13,14; }
main() { tiques /proc/$SF/task/$SF/stat; }
soma() { u=0; s=0; for t in /proc/$SF/task/*; do set -- $(tiques $t/stat); u=$((u + $1)); s=$((s + $2)); done; echo $u $s; }
am start -W -a android.settings.SETTINGS > /dev/null
sleep 2
dumpsys SurfaceFlinger --timestats -enable -clear > /dev/null
a=$(main); b=$(soma)
for k in 1 2 3 4 5 6; do input swipe 300 850 300 250 400; input swipe 300 250 300 850 400; done
c=$(main); d=$(soma)
q=$(dumpsys SurfaceFlinger --timestats -dump | grep -m1 totalFrames | tr -dc 0-9)
dumpsys SurfaceFlinger --timestats -disable > /dev/null
set -- $a $c; echo "main thread: user $(( $3 - $1 )) kernel $(( $4 - $2 )) ticks"
set -- $b $d; echo "process: user $(( $3 - $1 )) kernel $(( $4 - $2 )) ticks"
echo "frames composed: $q"
' | tr -d '\r'
