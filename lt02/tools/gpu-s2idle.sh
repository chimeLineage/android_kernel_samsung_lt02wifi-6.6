#!/bin/bash
# Forces N system suspends (s2idle) on the tablet while the boot animation
# draws, so the GPU is busy when the system goes to sleep, and counts what the
# kernel says: the cycles that slept, the aborts (and who aborted), the GPU
# hangs and the failed resets (lt02/tools/gpu_s2idle_resumo.py).
#
# Each cycle wakes the screen, restarts the boot animation (a stuck one stops
# submitting), lets it draw for 3 s and writes "mem" to /sys/power/state. A
# direct write ignores the wakeup sources (the android_usb one keeps the tablet
# awake while adb is connected), so the cycle sleeps even with the cable in;
# the tablet comes back on its next wakeup interrupt (the 88PM800 RTC, about a
# minute) and the script waits 3 s for the hang check before the next cycle.
# The device side runs detached (setsid), since adb drops while it sleeps.
#
# Reproduces the hang of the 2026-10-23 soak: "recover hung GPU!" one second
# after the resume, offending task BootAnimation.
#
# usage: lt02/tools/gpu-s2idle.sh [cycles]   (default 10)
# env:   ANDROID_SERIAL  the tablet (default 4100dca096e1a000)
#        SAIDA           where the dmesg and the summary go
#                        (default ~/Arquivo/Android/lt02wifi/saidas/gpu-s2idle)
# Prints the summary CSV; exits 1 if the GPU hung or failed to reset, 2 if the
# run did not finish.
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
N=${1:-10}
case "$N" in ''|*[!0-9]*|0) echo "usage: $0 [cycles]" >&2; exit 2 ;; esac
export ANDROID_SERIAL=${ANDROID_SERIAL:-4100dca096e1a000}
SAIDA=${SAIDA:-$HOME/Arquivo/Android/lt02wifi/saidas/gpu-s2idle}
RID=$(date +%Y%m%d-%H%M%S)
sh_() { timeout 15 adb shell "$1" 2>/dev/null | tr -d '\r'; }

[ "$(sh_ 'getprop ro.product.device')" = lt02wifi ] || { echo "PARE: o adb nao ve o lt02wifi ($ANDROID_SERIAL)" >&2; exit 2; }
[ "$(sh_ whoami)" = root ] || { echo "PARE: adb sem root" >&2; exit 2; }
KERNEL=$(sh_ 'uname -r')

DEV=$(mktemp); trap 'rm -f "$DEV"' EXIT
cat > "$DEV" <<EOF
#!/system/bin/sh
echo "gpu-s2idle $RID inicio $N" > /dev/kmsg
i=1
while [ \$i -le $N ]; do
  input keyevent KEYCODE_WAKEUP
  setprop ctl.stop bootanim
  setprop service.bootanim.exit 0
  setprop ctl.start bootanim
  sleep 3
  echo "gpu-s2idle $RID ciclo \$i" > /dev/kmsg
  echo mem > /sys/power/state
  sleep 3
  i=\$((i + 1))
done
setprop service.bootanim.exit 1
sleep 2
setprop ctl.stop bootanim
echo "gpu-s2idle $RID fim" > /dev/kmsg
EOF
adb push "$DEV" /data/local/tmp/gpu-s2idle-dev.sh > /dev/null || exit 2
sh_ 'chmod 755 /data/local/tmp/gpu-s2idle-dev.sh; setsid nohup /data/local/tmp/gpu-s2idle-dev.sh > /dev/null 2>&1 < /dev/null &' > /dev/null
echo "rodada $RID: $N ciclos no kernel $KERNEL (cada um dorme ate o proximo despertar, ~1 min)" >&2

limite=$(( $(date +%s) + N * 120 + 120 ))
# by the output, not the status: sh_ ends in tr, and adb drops while the tablet sleeps
until [ -n "$(sh_ "dmesg | grep 'gpu-s2idle $RID fim'")" ]; do
    [ "$(date +%s)" -lt "$limite" ] || { echo "PARE: a rodada $RID nao terminou em $((N * 120 + 120)) s" >&2; exit 2; }
    sleep 15
done

mkdir -p "$SAIDA"
D="$SAIDA/$RID"
mkdir -p "$D"
sh_ dmesg > "$D/dmesg.txt"
echo "$KERNEL" > "$D/kernel.txt"
python3 -I "$K/lt02/tools/gpu_s2idle_resumo.py" "$D/dmesg.txt" "$RID" | tee "$D/resumo.csv"
rc=${PIPESTATUS[0]}
echo "ciclos,suspensoes,abortos,gpu_recusou,travadas,resets_falhos,dispositivos ($D)" >&2
exit "$rc"
