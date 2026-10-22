#!/bin/bash
# Frequency change stress on the SM-T210's 6.6: N changes through every ordered pair
# of the policy's operating points (scaling_available_frequencies), on the userspace
# governor, while two md5 loops keep both cores busy. Then checks that the
# kernel logged no pxa988-clk error, that cpufreq counted the changes, that the
# registers hold the last point asked, and puts the governor back. Prints the
# time per change, as the shell sees it (sysfs write included). Needs adb root
# and /data/local/tmp/regread on the tablet.
#
# usage: lt02/tools/cpufreq-estresse.sh [N] [serial]   (default 4000, 4100dca096e1a000)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
N=${1:-4000}
S=${2:-4100dca096e1a000}
A=(adb -s "$S")
P=/sys/devices/system/cpu/cpu0/cpufreq
REGS="0xd428280c 0xd42828c4 0xd4050034 0xd4090104 0xd405001c 0xd4090108"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
sh_t() { "${A[@]}" shell "$1" | tr -d '\r'; }
case "$N" in ''|*[!0-9]*) echo "N is not a number: $N"; exit 2 ;; esac

[ "$(sh_t "id -u")" = 0 ] || { echo "adb is not root on $S"; exit 2; }
gov=$(sh_t "cat $P/scaling_governor")
antes=$(sh_t "cat $P/stats/total_trans")
erros_antes=$(sh_t "dmesg | grep -c 'pxa988-clk: cpu:' || true")
# every ordered pair of the policy's points, then back to 1205 at the end
sh_t "P=$P; N=$N"'
up() { read u r < /proc/uptime; echo $(( ${u%.*} * 1000 + (1${u#*.} - 100) * 10 )); }
echo userspace > $P/scaling_governor
(while :; do dd if=/dev/zero bs=1048576 count=16 2>/dev/null | md5sum >/dev/null; done) & c1=$!
(while :; do dd if=/dev/zero bs=1048576 count=16 2>/dev/null | md5sum >/dev/null; done) & c2=$!
pts=$(cat $P/scaling_available_frequencies); seq=""; last=""
# no point twice in a row: cpufreq does not count a write of the frequency it runs at
for x in $pts; do for y in $pts; do
    [ $x = $y ] && continue
    [ "$x" = "$last" ] || seq="$seq $x"
    seq="$seq $y"; last=$y
done; done
seq=${seq# }
# the next round starts right after the last point: a first point equal to it is dropped
[ "${seq%% *}" != "$last" ] || seq=${seq#* }
# start from a point the first write changes
echo $last > $P/scaling_setspeed
i=0; a=$(up)
while [ $i -lt $N ]; do
    for f in $seq; do echo $f > $P/scaling_setspeed; i=$((i + 1)); done
done
echo 1205000 > $P/scaling_setspeed
b=$(up); kill $c1 $c2
echo "changes=$i ms=$((b - a))"' > "$T/saida"
cat "$T/saida"
depois=$(sh_t "cat $P/stats/total_trans")
erros=$(sh_t "dmesg | grep -c 'pxa988-clk: cpu:' || true")
sh_t "/data/local/tmp/regread $REGS" > "$T/regs.txt"
core=$(python3 -I "$K/lt02/tools/clocks-soc.py" "$T/regs.txt" | awk '$1 == "core" {print $2}')
sh_t "echo $gov > $P/scaling_governor"
feitas=$(sed -n 's/^changes=\([0-9]*\) .*/\1/p' "$T/saida")
ms=$(sed -n 's/.* ms=\([0-9]*\)$/\1/p' "$T/saida")
echo "cpufreq total_trans $antes -> $depois; pxa988-clk errors $erros_antes -> $erros; core $core MHz at the end"
[ -n "$feitas" ] && [ "$feitas" -gt 0 ] && echo "$((ms * 1000 / feitas)) us per change, shell and sysfs included"
falhas=0
[ "$erros" = "$erros_antes" ] || { echo "the kernel logged pxa988-clk errors:"; sh_t "dmesg | grep 'pxa988-clk: cpu:' | tail -5"; falhas=1; }
[ -n "$feitas" ] && [ "$((depois - antes))" -ge "$feitas" ] || { echo "cpufreq counted $((depois - antes)) changes for $feitas asked"; falhas=1; }
[ "$core" = 1205 ] || { echo "the registers say $core MHz after the last change to 1205"; falhas=1; }
[ $falhas = 0 ]
