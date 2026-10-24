#!/bin/bash
# Gate test of lt02/tools/rail_trace.py with a hand-made trace in the format the tablet writes (24/10): the
# start marker, 2 s with the GPU off at 1050 mV, then on at 624 MHz and 1312.5 mV for 1 s, then at 416 MHz for
# 2 s, the rail down to 1137.5 mV after 1 s of that, then off; and the refusals. <1 s.
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
R=$K/lt02/tools/rail_trace.py
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FALHA $1: '$2', esperado '$3'"; falhas=$((falhas + 1)); fi; }
cat > "$T/t" <<'FIM'
# tracer: nop
              sh-2157    [001] .....   100.000000: tracing_mark_write: estado gpu_on=0 gpu_hz=624000000 uv=1050000 cpu_khz=312000
    c0400000.gpu-43      [001] d..1.   102.000000: clk_enable_complete: gc_mix
    c0400000.gpu-43      [001] d..1.   102.000000: regulator_set_voltage_complete: name=vcc_main, val=1312500
    c0400000.gpu-43      [001] d..1.   102.000000: clk_enable_complete: gc_clk
     kworker/0:0-2156    [000] .....   103.000000: clk_set_rate_complete: gc_mix 416000000
     kworker/0:0-2156    [000] .....   103.000000: cpu_frequency: state=312000 cpu_id=0
     kworker/0:0-2156    [000] .....   104.000000: regulator_set_voltage_complete: name=vcc_main, val=1137500
     kworker/0:0-2156    [000] .....   104.000000: regulator_set_voltage_complete: name=ldo9, val=3300000
    c0400000.gpu-43      [001] d..1.   105.000000: clk_disable_complete: gc_clk
     kworker/0:0-2156    [000] .....   106.000000: cpu_frequency: state=624000 cpu_id=1
FIM
out=$(python3 -I "$R" "$T/t")
confere "span and GPU-on time" "$(echo "$out" | sed -n 1p)" "span_s=6.00 events=8 gpu_on_s=3.00"
confere "whole-span share per voltage" "$(echo "$out" | grep '^rail_at_uv' | paste -sd' ')" \
    "rail_at_uv 1050000 33.3% rail_at_uv 1137500 33.3% rail_at_uv 1312500 33.3%"
confere "rail changes (vcc_main only)" "$(echo "$out" | grep '^rail_changes')" "rail_changes=2"
confere "GPU-on share per rate" "$(echo "$out" | grep '^gpu_on_at_hz' | paste -sd' ')" \
    "gpu_on_at_hz 416000000 66.7% gpu_on_at_hz 624000000 33.3%"
confere "GPU-on share per voltage (ldo9 ignored)" "$(echo "$out" | grep '^gpu_on_at_uv' | paste -sd' ')" \
    "gpu_on_at_uv 1137500 33.3% gpu_on_at_uv 1312500 66.7%"
confere "time-weighted rail" "$(echo "$out" | tail -1)" "uv_avg=1166667 uv_avg_gpu_on=1254167"
grep -v tracing_mark "$T/t" > "$T/s"; python3 -I "$R" "$T/s" > /dev/null 2>&1; confere "no start marker exits 2" "$?" 2
python3 -I "$R" > /dev/null 2>&1; confere "usage error exits 2" "$?" 2
[ "$falhas" = 0 ] && echo "test-rail-trace: ok" || { echo "test-rail-trace: $falhas falhas"; exit 1; }
