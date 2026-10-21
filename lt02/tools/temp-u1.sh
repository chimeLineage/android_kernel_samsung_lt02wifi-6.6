#!/bin/bash
# Logs the PXA988 die temperature during a U1 run, over adb as root, to tell
# whether a hang comes with heat (the 6.6 has no cpufreq or thermal driver
# yet; the vendor 3.4 cooled at 85 C, drivers/thermal/pxa988_thermal.c:81).
# The sensor (APB 0xd4013200, clock APBC_DROTS 0xd4015058, pxa988_thermal.c:
# 34-60, regs-apbc.h:104) measures from 80 C up only, in steps of 2.5 C, as a
# 4-bit Gray code with a "measured" flag (TS_READ bit 4); like the vendor's Zx
# path, each sample restarts the measure with TSEN_TEMP_ON and reads it back.
# Writes "<host time> <uptime s> <TS_READ hex> <temp>" to <out file>, with
# temp "<=80" when the code is 0 and "?" with no measure flag. Needs
# lt02/tools/regread pushed (it pushes it) and adb root on the 6.6.
#
# usage: lt02/tools/temp-u1.sh <out file> [interval s]   (default 5)
# env:   SERIAL (default 4100dca096e1a000), REGREAD (default ../kernel-6.6-out/tools/regread),
#        WAIT_S seconds to wait for adb root (default 900)
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:?usage: lt02/tools/temp-u1.sh <out file> [interval s]}
INTERVAL=${2:-5}
SERIAL=${SERIAL:-4100dca096e1a000}
REGREAD=${REGREAD:-$(cd "$K/.." && pwd)/kernel-6.6-out/tools/regread}
WAIT_S=${WAIT_S:-900}
A=(adb -s "$SERIAL")
[ -x "$REGREAD" ] || { echo "no regread: $REGREAD"; exit 2; }

# decode <TS_READ hex>: the vendor's gray_decode() and (n * 5 / 2 + 80)
decode() {
    python3 -I -c '
import sys
v = int(sys.argv[1], 16)
if not v & 0x10:
    print("?"); sys.exit()
g = v & 0xf
n = g & 8
t = n >> 3
for i in (2, 1, 0):
    t = ((g >> i) & 1) ^ t
    n |= t << i
print("<=80" if n == 0 else f"{n * 5 / 2 + 80:g}")' "$1"
}

fim=$((SECONDS + WAIT_S))
until [ "$(timeout 10 "${A[@]}" shell id -u 2>/dev/null | tr -d '\r')" = 0 ]; do
    [ $SECONDS -lt $fim ] || { echo "$(date '+%F %T') never adb root in $WAIT_S s" >> "$OUT"; exit 3; }
    timeout 10 "${A[@]}" root > /dev/null 2>&1
    sleep 3
done
timeout 20 "${A[@]}" push "$REGREAD" /data/local/tmp/regread > /dev/null || { echo "push failed" >> "$OUT"; exit 1; }
timeout 10 "${A[@]}" shell chmod 755 /data/local/tmp/regread
# clock on, out of reset (APBC: 0x7 then 0x3), chopper on, high range, sensor out of reset
timeout 10 "${A[@]}" shell /data/local/tmp/regread 0xd4015058=0x7 0xd4015058=0x3 0xd4013220=0x5 >> "$OUT" 2>&1
echo "$(date '+%F %T') sensor on" >> "$OUT"
while :; do
    r=$(timeout 10 "${A[@]}" shell "cut -d' ' -f1 /proc/uptime; /data/local/tmp/regread 0xd4013220=0x5 0xd4013220=0xd sleep=100 0xd4013224" 2>/dev/null | tr -d '\r')
    [ -n "$r" ] || { echo "$(date '+%F %T') adb gone" >> "$OUT"; exit 0; }
    up=$(echo "$r" | head -1)
    ts=$(echo "$r" | grep -io '0xd4013224[^0-9a-fx]*0x[0-9a-f]*' | grep -io '0x[0-9a-f]*$' | tail -1)
    echo "$(date '+%F %T') $up ${ts:-none} $( [ -n "$ts" ] && decode "$ts" || echo ?)" >> "$OUT"
    sleep "$INTERVAL"
done
