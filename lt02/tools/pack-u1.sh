#!/bin/bash
# Packs a U1 build (lt02/build.sh u1) to start the Lineage 17.1 userspace: the
# kernel mounts the 17.1 system image as root and runs its /init, and the
# Android arguments go in the DT bootargs, which the Sbl reads instead of the
# boot.img command line (lt02/ANDROID10.md, "Root on the system image" and
# "Coming back to TWRP"):
#   root=/dev/mmcblk0p14             SYSTEM, numbered as on the 3.4 (the DT mmc aliases)
#   rootfstype=ext4 rootwait         the eMMC may probe after the root mount starts
#   rootflags=ro                     a read-only superblock: the Sbl appends "rw" after
#                                    these arguments, and the last of "ro"/"rw" wins
#   init=/init                       the system root's /init -> /system/bin/init
#   androidboot.hardware=pxa988      /fstab.pxa988 and init.pxa988.rc
#   androidboot.selinux=permissive   what the 3.4 had in its CONFIG_CMDLINE
#   androidboot.boot_devices=...     the eMMC host, for /dev/block/by-name
#   androidboot.lt02_kernel=6.6      the 17.1 kernel66.rc: adb over configfs
#   printk.devkmsg=on                the init's lines stay in the ramoops log
#   log_buf_len=1M                   the size of the ramoops console
#   lt02_bootguard.deadline=<s>      the watchdog resets an unfinished boot
#
# usage: lt02/tools/pack-u1.sh <u1 output dir> [deadline s]   (default 600)
# env:   BOOT171  the 17.1 boot.img, for its header (default boot17/b13/boot.img), also for bootimg.sh
#        U1_EXTRA more bootargs, after these (lt02_bootguard.hold=1 for a hang-rate run)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
E=${1:?usage: lt02/tools/pack-u1.sh <u1 output dir> [deadline s]}
PRAZO=${2:-600}
BOOT171=${BOOT171:-$HOME/Arquivo/Android/lt02wifi/boot17/b13/boot.img}
case "$(basename "$E")" in u1-*) ;; *) echo "not a U1 output dir: $E"; exit 2 ;; esac
case "$PRAZO" in ''|*[!0-9]*) echo "deadline is not a number of seconds: $PRAZO"; exit 2 ;; esac
BOOT171=$BOOT171 EXTRA_BOOTARGS="root=/dev/mmcblk0p14 rootfstype=ext4 rootwait rootflags=ro init=/init \
androidboot.hardware=pxa988 androidboot.selinux=permissive \
androidboot.boot_devices=soc/d4200000.axi/d4281000.mmc androidboot.lt02_kernel=6.6 printk.devkmsg=on \
log_buf_len=1M lt02_bootguard.deadline=$PRAZO${U1_EXTRA:+ $U1_EXTRA}" \
    bash "$K/lt02/bootimg.sh" "$E"
