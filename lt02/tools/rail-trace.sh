#!/bin/bash
# Records on the tablet, with ftrace, the GPU core clock (gc_clk on/off and its rate), the rail voltage
# (vcc_main, BUCK1) and the frequency of the cores for <seconds>, while an optional command runs on the
# tablet, and sums them up with lt02/tools/rail_trace.py: how long the GPU was on, at which rate and at
# which rail voltage. Unlike a sampling loop it does not wake the cores itself (each sample would push
# ondemand up and read its own peak).
# usage: lt02/tools/rail-trace.sh <seconds> <label> ['<command on the tablet>']
#        (SAIDAS=<dir>, default ~/Arquivo/Android/lt02wifi/saidas/rail; ANDROID_SERIAL, default
#        4100dca096e1a000). Needs root, the 6.6 kernel and debugfs.
set -eu
K=$(cd "$(dirname "$0")/../.." && pwd)
SECS=${1:?usage: $0 <seconds> <label> [command]}
LABEL=${2:?usage: $0 <seconds> <label> [command]}
CMD=${3:-}
case "$SECS" in '' | *[!0-9]*) echo "seconds is a whole number" >&2; exit 2 ;; esac
case "$LABEL" in *[!A-Za-z0-9._-]*) echo "label: letters, digits, . _ -" >&2; exit 2 ;; esac
export ANDROID_SERIAL=${ANDROID_SERIAL:-4100dca096e1a000}
SAIDAS=${SAIDAS:-$HOME/Arquivo/Android/lt02wifi/saidas/rail}
sh_() { timeout $((SECS + 120)) adb shell "$1" | tr -d '\r'; }
[ "$(sh_ 'getprop ro.boot.lt02_kernel')" = 6.6 ] || { echo "STOP: the tablet is not on the 6.6 kernel" >&2; exit 2; }
[ "$(sh_ whoami)" = root ] || { echo "STOP: adb is not root" >&2; exit 2; }
sh_ 'ls /sys/kernel/debug/tracing/trace_marker' | grep -q trace_marker || { echo "STOP: no tracefs under debugfs" >&2; exit 2; }
D="$SAIDAS/$(date +%Y%m%d-%H%M)-$LABEL"
mkdir -p "$D"
EVENTS="clk/clk_enable_complete clk/clk_disable_complete clk/clk_set_rate_complete regulator/regulator_set_voltage_complete power/cpu_frequency"
sh_ "T=/sys/kernel/debug/tracing; echo 0 > \$T/tracing_on; echo > \$T/trace; echo 4096 > \$T/buffer_size_kb
for e in $EVENTS; do echo 1 > \$T/events/\$e/enable; done
echo 1 > \$T/tracing_on
C=/sys/kernel/debug/clk/gc_clk; on=0; [ \$(cat \$C/clk_enable_count) -gt 0 ] && on=1
echo \"estado gpu_on=\$on gpu_hz=\$(cat \$C/clk_rate) uv=\$(cat /sys/class/regulator/regulator.1/microvolts) cpu_khz=\$(cat /sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq)\" > \$T/trace_marker
$CMD
sleep $SECS
echo 0 > \$T/tracing_on
cat \$T/trace > /data/local/tmp/rail-trace.txt
for e in $EVENTS; do echo 0 > \$T/events/\$e/enable; done"
adb pull /data/local/tmp/rail-trace.txt "$D/trace.txt" > /dev/null
python3 -I "$K/lt02/tools/rail_trace.py" "$D/trace.txt" | tee "$D/resumo.txt"
echo "out: $D"
