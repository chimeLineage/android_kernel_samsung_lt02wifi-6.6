#!/bin/bash
# Watches this PC's USB bus for the SM-T210's serial gadget (the 6.6 stages
# from D8 on) while a run goes: every 2 s, whether a device with the gadget's
# IDs is attached, and on each change a line with the time, its speed
# (Mb/s, 480 = high speed), product and tty. Reads only sysfs, needs no group.
# Ends after <seconds> with a summary: first and last time seen, or never.
#
# usage: lt02/tools/vigia-usb.sh <seconds> [vid:pid]   (default 0525:a4a7, g_serial)
set -u
DUR=${1:?usage: lt02/tools/vigia-usb.sh <seconds> [vid:pid]}
ID=${2:-0525:a4a7}
VID=${ID%%:*}; PID=${ID##*:}
case "$DUR" in ''|*[!0-9]*) echo "seconds is not a number: $DUR"; exit 2 ;; esac

acha() {  # prints "<speed> <product> <tty>" of the first matching device, or nothing
    local d tty
    for d in /sys/bus/usb/devices/*; do
        [ "$(cat "$d/idVendor" 2>/dev/null)" = "$VID" ] || continue
        [ "$(cat "$d/idProduct" 2>/dev/null)" = "$PID" ] || continue
        tty=$(ls -d "$d"/*/tty/tty* 2>/dev/null | head -1)
        echo "$(cat "$d/speed") $(tr ' ' _ < "$d/product" 2>/dev/null || echo -) ${tty##*/}"
        return
    done
}

fim=$((SECONDS + DUR)); antes=; primeiro=; ultimo=
while [ $SECONDS -lt $fim ]; do
    agora=$(acha)
    if [ "$agora" != "$antes" ]; then
        echo "$(date '+%F %T') ${agora:-ausente}"
        antes=$agora
    fi
    if [ -n "$agora" ]; then
        [ -n "$primeiro" ] || primeiro=$(date '+%T')
        ultimo=$(date '+%T')
    fi
    sleep 2
done
if [ -n "$primeiro" ]; then echo "== $ID visto de $primeiro a $ultimo"; else echo "== $ID nunca apareceu em $DUR s"; fi
