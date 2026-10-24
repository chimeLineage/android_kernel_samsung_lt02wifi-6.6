#!/bin/bash
# Runs <scans> Wi-Fi scans on the tablet with the firmware's scan reports in the kernel log (mwifiex
# debug_mask CMD_D) and checks with lt02/tools/wifi_scan_sinal.py that the signal cfg80211 keeps for each
# BSS (what iw and Android see) is the one read on the BSS's own channel. Before the fix of 24/10 mwifiex
# told cfg80211 the channel of the DS IE, so the reading of the last channel that heard the beacon won:
# the access point of channel 6, at -47 dBm on its channel, showed -78 to -82 dBm from channels 11 and 13
# about half the time, under Android's -80 dBm cut.
# usage: lt02/tools/wifi-scan-sinal.sh <scans> <label>   (SAIDAS=<dir>, default
#        ~/Arquivo/Android/lt02wifi/saidas/wifi66/scan; ANDROID_SERIAL, default 4100dca096e1a000)
# Needs the 6.6 kernel, adb root, debugfs and Wi-Fi on. Writes dmesg.txt, iw.txt and resumo.txt; the debug
# mask goes back to what it was. Exit 0 when every BSS is right, 1 when one is wrong.
set -eu
K=$(cd "$(dirname "$0")/../.." && pwd)
SCANS=${1:?usage: $0 <scans> <label>}
LABEL=${2:?usage: $0 <scans> <label>}
case "$SCANS" in '' | *[!0-9]*) echo "scans is a whole number" >&2; exit 2 ;; esac
case "$LABEL" in *[!A-Za-z0-9._-]*) echo "label: letters, digits, . _ -" >&2; exit 2 ;; esac
export ANDROID_SERIAL=${ANDROID_SERIAL:-4100dca096e1a000}
SAIDAS=${SAIDAS:-$HOME/Arquivo/Android/lt02wifi/saidas/wifi66/scan}
sh_() { timeout $((SCANS * 20 + 60)) adb shell "$1" | tr -d '\r'; }
M=/sys/kernel/debug/mwifiex/mlan0/debug_mask
[ "$(sh_ 'getprop ro.boot.lt02_kernel')" = 6.6 ] || { echo "STOP: the tablet is not on the 6.6 kernel" >&2; exit 2; }
[ "$(sh_ whoami)" = root ] || { echo "STOP: adb is not root" >&2; exit 2; }
sh_ "cat $M" | grep -q 'debug mask=' || { echo "STOP: no $M (debugfs or mwifiex missing)" >&2; exit 2; }
D="$SAIDAS/$(date +%Y%m%d-%H%M)-$LABEL"
mkdir -p "$D"
# A scan Android started at the same time makes iw's fail with EBUSY: that scan is tried again, up to 5
# times, and one that never ran is said on stderr.
sh_ "old=\$(sed -n 's/debug mask=//p' $M); echo \$((old | 0x20000)) > $M
for i in \$(seq 1 $SCANS); do
  for t in 1 2 3 4 5; do
    echo \"wifi-scan-sinal: scan \$i\" > /dev/kmsg
    if iw dev wlan0 scan > /data/local/tmp/iw-scan.txt 2> /data/local/tmp/iw-scan.err; then
      echo \"== scan \$i\" >> /data/local/tmp/iw-todos.txt; cat /data/local/tmp/iw-scan.txt >> /data/local/tmp/iw-todos.txt
      break
    fi
    [ \$t = 5 ] && echo \"scan \$i did not run: \$(cat /data/local/tmp/iw-scan.err)\" >&2
    sleep 2
  done
done
echo \$old > $M
dmesg > /data/local/tmp/scan-dmesg.txt" < /dev/null
sh_ 'cat /data/local/tmp/iw-todos.txt; rm /data/local/tmp/iw-todos.txt' > "$D/iw.txt"
sh_ 'cat /data/local/tmp/scan-dmesg.txt' > "$D/dmesg.txt"
echo "kernel: $(sh_ 'uname -v')" > "$D/resumo.txt"
set +e
python3 -I "$K/lt02/tools/wifi_scan_sinal.py" "$D/dmesg.txt" "$D/iw.txt" >> "$D/resumo.txt"
rc=$?
set -e
cat "$D/resumo.txt"
echo "out: $D"
exit $rc
