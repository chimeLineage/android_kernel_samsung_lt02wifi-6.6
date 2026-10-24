#!/bin/bash
# Resets the Wi-Fi card of the tablet (mwifiex debugfs "reset", the same path as the driver's own reset
# after a command timeout) <rounds> times and checks that the connection comes back each time: the default
# route through wlan0 has to go away, come back and answer pings to the gateway within LIMITE seconds.
# Before the fix of 24/10 (the SDIO multi-port state kept across the reset) no reset ever came back: the
# restarted firmware filled data port 1, the driver waited on the port it had reached, and the next
# command (WMM_GET_STATUS 0x71 or DEAUTH 0x24) timed out.
# Each reset also costs Android one Wi-Fi restart: the driver takes the interface down, wificond aborts on
# ENODEV and WifiSelfRecovery brings Wi-Fi back, at most twice an hour; the third time it turns Wi-Fi off.
# When the framework log says so, 15 s into a round, the script turns Wi-Fi back on (svc wifi enable) and
# says so on that round's line, so rounds past the second still weigh the driver.
# usage: lt02/tools/wifi-reset.sh <rounds> <label>   (LIMITE=<s>, default 90; SAIDAS=<dir>, default
#        ~/Arquivo/Android/lt02wifi/saidas/wifi66/reset; ANDROID_SERIAL, default 4100dca096e1a000)
# Needs the 6.6 kernel, adb root, debugfs and a connected Wi-Fi. Writes, per round, the kernel log since
# the reset (dmesg-N.txt), and resumo.txt. Exit 0 when every round came back, 1 when one did not.
set -eu
ROUNDS=${1:?usage: $0 <rounds> <label>}
LABEL=${2:?usage: $0 <rounds> <label>}
LIMITE=${LIMITE:-90}
case "$ROUNDS" in '' | *[!0-9]*) echo "rounds is a whole number" >&2; exit 2 ;; esac
case "$LIMITE" in '' | *[!0-9]*) echo "LIMITE is a whole number of seconds" >&2; exit 2 ;; esac
case "$LABEL" in *[!A-Za-z0-9._-]*) echo "label: letters, digits, . _ -" >&2; exit 2 ;; esac
export ANDROID_SERIAL=${ANDROID_SERIAL:-4100dca096e1a000}
SAIDAS=${SAIDAS:-$HOME/Arquivo/Android/lt02wifi/saidas/wifi66/reset}
sh_() { timeout $((LIMITE + 60)) adb shell "$1" | tr -d '\r'; }
R=/sys/kernel/debug/mwifiex/mlan0/reset
ROUTE='ip route show table all | grep -q "^default via .* dev wlan0"'
[ "$(sh_ 'getprop ro.boot.lt02_kernel')" = 6.6 ] || { echo "STOP: the tablet is not on the 6.6 kernel" >&2; exit 2; }
[ "$(sh_ whoami)" = root ] || { echo "STOP: adb is not root" >&2; exit 2; }
sh_ "ls $R" | grep -q reset || { echo "STOP: no $R (debugfs or mwifiex missing)" >&2; exit 2; }
sh_ "$ROUTE && echo rota" | grep -q rota || { echo "STOP: Wi-Fi not connected before the first reset" >&2; exit 2; }
D="$SAIDAS/$(date +%Y%m%d-%H%M)-$LABEL"
mkdir -p "$D"
uname_=$(sh_ 'uname -v')
echo "kernel: $uname_" | tee "$D/resumo.txt"
falhas=0
for n in $(seq 1 "$ROUNDS"); do
    # On the tablet: uptime in centiseconds (mksh arithmetic is 32-bit), the reset, then once a second:
    # the route gone at least once, then back with the gateway answering.
    out=$(sh_ "cs() { read u _ < /proc/uptime; echo \${u%.*}\${u#*.}; }
t0=\$(cs); d0=\$(date +'%m-%d %H:%M:%S.000'); echo t0=\${t0}; echo 1 > $R; gone=0; r=nao; olhou=0
while [ \$(( \$(cs) - t0 )) -lt $((LIMITE * 100)) ]; do
  if [ \$olhou = 0 ] && [ \$(( \$(cs) - t0 )) -ge 1500 ]; then
    olhou=1
    if logcat -d -T \"\$d0\" -s WifiSelfRecovery 2> /dev/null | grep -q 'Already restarted wifi'; then
      echo religou=1; svc wifi enable
    fi
  fi
  if $ROUTE; then
    if [ \$gone = 1 ]; then
      gw=\$(ip route show table all | sed -n 's/^default via \([0-9.]*\) dev wlan0.*/\1/p' | head -1)
      ping -c 2 -W 1 \$gw > /dev/null 2>&1 && { r=\$(( \$(cs) - t0 )); break; }
    fi
  else gone=1; fi
  sleep 1
done
echo r=\$r")
    t0=$(echo "$out" | sed -n 's/^t0=//p')
    r=$(echo "$out" | sed -n 's/^r=//p')
    nota=
    echo "$out" | grep -q '^religou=1' && nota=" (WifiSelfRecovery had given up: Wi-Fi turned back on)"
    # The kernel log from the reset on: lines stamped at or after t0.
    sh_ dmesg | awk -v t0="$t0" '{ if (match($0, /^\[ *[0-9]+\.[0-9]+\]/)) {
        s = substr($0, RSTART + 1, RLENGTH - 2); gsub(/ /, "", s); split(s, p, ".");
        if (p[1] * 100 + substr(p[2], 1, 2) >= t0) print } }' > "$D/dmesg-$n.txt"
    timeouts=$(grep -c "Timeout cmd" "$D/dmesg-$n.txt" || true)
    if [ "$r" = nao ] || [ -z "$r" ]; then
        falhas=$((falhas + 1))
        echo "round $n: did NOT come back in $LIMITE s, command timeouts=$timeouts$nota" | tee -a "$D/resumo.txt"
        # The connection is gone for good: later rounds would only reset a dead card.
        break
    fi
    echo "round $n: back in $((r / 100)).$(printf %02d $((r % 100))) s, command timeouts=$timeouts$nota" \
        | tee -a "$D/resumo.txt"
done
echo "failures=$falhas of $n rounds" | tee -a "$D/resumo.txt"
echo "out: $D"
[ "$falhas" = 0 ]
