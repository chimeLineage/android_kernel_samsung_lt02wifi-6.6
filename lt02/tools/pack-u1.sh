#!/bin/bash
# Packs a U1 build (lt02/build.sh u1) with the Lineage 17.1 userspace: the 17.1
# boot ramdisk with its fstab for the 6.6 (lt02/tools/ramdisk-u1.py) and the
# Android arguments in the DT bootargs, which the Sbl reads instead of the
# boot.img command line (lt02/ANDROID10.md, "Coming back to TWRP"):
#   androidboot.hardware=pxa988      /fstab.pxa988 and init.pxa988.rc
#   androidboot.selinux=permissive   what the 3.4 had in its CONFIG_CMDLINE
#   androidboot.boot_devices=...     the eMMC host, for /dev/block/by-name
#   androidboot.lt02_kernel=6.6      the 17.1 kernel66.rc: adb over configfs
#   printk.devkmsg=on                the init's lines stay in the ramoops log
#   log_buf_len=1M                   the size of the ramoops console
#   lt02_bootguard.deadline=<s>      the watchdog resets an unfinished boot
#
# usage: lt02/tools/pack-u1.sh <u1 output dir> [deadline s]   (default 600)
# env:   BOOT171  the 17.1 boot.img (default boot17/b13/boot.img), also for bootimg.sh
#        U1_EXTRA more bootargs, after these (lt02_bootguard.hold=1 for a hang-rate run)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
E=${1:?usage: lt02/tools/pack-u1.sh <u1 output dir> [deadline s]}
PRAZO=${2:-600}
BOOT171=${BOOT171:-$HOME/Arquivo/Android/lt02wifi/boot17/b13/boot.img}
case "$(basename "$E")" in u1-*) ;; *) echo "not a U1 output dir: $E"; exit 2 ;; esac
case "$PRAZO" in ''|*[!0-9]*) echo "deadline is not a number of seconds: $PRAZO"; exit 2 ;; esac
python3 -I "$K/lt02/tools/ramdisk-u1.py" "$BOOT171" "$E/ramdisk-u1.gz"
BOOT171=$BOOT171 RAMDISK=$E/ramdisk-u1.gz EXTRA_BOOTARGS="androidboot.hardware=pxa988 \
androidboot.selinux=permissive androidboot.boot_devices=soc/d4200000.axi/d4281000.mmc \
androidboot.lt02_kernel=6.6 printk.devkmsg=on log_buf_len=1M lt02_bootguard.deadline=$PRAZO${U1_EXTRA:+ $U1_EXTRA}" \
    bash "$K/lt02/bootimg.sh" "$E"
