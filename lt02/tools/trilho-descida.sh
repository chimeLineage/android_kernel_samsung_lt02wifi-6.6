#!/bin/bash
# Checks on the SM-T210's 6.6 that the rail (drivers/devfreq/pxa988-ddr.c)
# goes up at once and down only after its delay: with the cores at the top
# point the BUCK1 regulator (vcc_main) reads the top level; right after the
# change to the bottom point it still does; half a second later it reads
# less, and no less than level 0. The levels come from the driver's "rail:
# fused profile" line in dmesg, in BUCK1 steps. Puts the governor back.
# Needs adb root.
#
# usage: lt02/tools/trilho-descida.sh [serial]   (default 4100dca096e1a000)
set -euo pipefail
S=${1:-4100dca096e1a000}
A=(adb -s "$S")
P=/sys/devices/system/cpu/cpu0/cpufreq
sh_t() { "${A[@]}" shell "$1" | tr -d '\r'; }

[ "$(sh_t "id -u")" = 0 ] || { echo "adb is not root on $S"; exit 2; }
mv=$({ sh_t "dmesg | grep 'rail: fused profile'" || true; } | sed -n 's/.*, \([0-9]*\)\/[0-9]*\/[0-9]*\/\([0-9]*\) mV.*/\1 \2/p' | tail -1)
[ -n "$mv" ] || { echo "no rail line in dmesg: the kernel has no rail"; exit 2; }
set -- $mv
uv() { echo $((600000 + ($1 * 1000 - 600000) / 12500 * 12500)); }
baixo=$(uv "$1"); topo=$(uv "$2")
reg=$(sh_t 'for r in /sys/class/regulator/regulator.*; do [ "$(cat $r/name)" = vcc_main ] && echo $r/microvolts; done; true')
[ -n "$reg" ] || { echo "no vcc_main regulator"; exit 2; }
pts=$(sh_t "cat $P/scaling_available_frequencies")
min=${pts%% *}; max=$(echo $pts | awk '{print $NF}')
gov=$(sh_t "cat $P/scaling_governor")

# one shell for the three reads, so adb's own delay stays out of the window
saida=$(sh_t "echo userspace > $P/scaling_governor; echo $max > $P/scaling_setspeed; sleep 1
a=\$(cat $reg); echo $min > $P/scaling_setspeed; b=\$(cat $reg); sleep 0.5; c=\$(cat $reg)
echo \$a \$b \$c; echo $gov > $P/scaling_governor")
set -- $saida
echo "levels $baixo..$topo uV; at $max kHz $1, right after $min kHz $2, 0.5 s later $3"
falhas=0
[ "$1" = "$topo" ] || { echo "at the top point the rail is not at the top level"; falhas=$((falhas + 1)); }
[ "$2" = "$topo" ] || { echo "the rail went down at once, with no delay"; falhas=$((falhas + 1)); }
[ "$3" -lt "$topo" ] && [ "$3" -ge "$baixo" ] || { echo "the rail did not come down within 0.5 s"; falhas=$((falhas + 1)); }
echo "governor back to $(sh_t "cat $P/scaling_governor"); $falhas failure(s)"
[ $falhas = 0 ]
