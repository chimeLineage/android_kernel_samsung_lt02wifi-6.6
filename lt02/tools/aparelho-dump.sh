#!/bin/bash
# Collects, read-only, what the 6.6 DT still needs from a running vendor 3.4
# kernel on the SM-T210: command line and ATAGs, iomem and interrupts,
# framebuffer layout (fbinfo), regulators, GPIO state, I2C/SDIO/MMC devices,
# cpufreq and the kernel log. On the tablet it only copies fbinfo to
# /data/local/tmp and mounts debugfs if it is not mounted. Needs the tablet
# in Android with adb as root.
#
# usage: lt02/tools/aparelho-dump.sh [out dir]
#        default ~/Arquivo/Android/lt02wifi/boot66/dump-<date>
# env:   S  adb serial (default the SM-T210's), CLANG_DIR to build fbinfo
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
S=${S:-4100dca096e1a000}
A="adb -s $S"
OUT=${1:-$HOME/Arquivo/Android/lt02wifi/boot66/dump-$(date +%Y%m%d-%H%M)}
CLANG_DIR=${CLANG_DIR:-$HOME/BuildDir/lineage-24/prebuilts/clang/host/linux-x86/clang-r547379/bin}

[ "$(adb devices | awk -v s="$S" '$1==s {print $2}')" = device ] \
    || { echo "tablet $S is not in Android with adb (adb devices)"; exit 1; }
[ "$($A shell id -u | tr -d '\r')" = 0 ] \
    || { echo "adb is not root on the tablet: run 'adb -s $S root' first"; exit 1; }
mkdir -p "$OUT" || exit 1

"$CLANG_DIR/clang" --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding \
    -fno-stack-protector -fno-pic -nostdlib -static -fuse-ld=lld -Wl,-e,_start \
    -Wall -Wextra -Werror -o "$OUT/fbinfo" "$K/lt02/tools/fbinfo.c" \
    || { echo "fbinfo did not build"; exit 1; }

falhas=0
# grab <file> <shell command>: the command's output, its exit status recorded
grab() {
    local f=$1; shift
    $A shell "$* ; echo \"[rc=\$?]\"" > "$OUT/$f" 2>&1
    tail -1 "$OUT/$f" | grep -q '^\[rc=0\]' || { echo "  $f: rc not 0 (see the file)"; falhas=$((falhas + 1)); }
}

echo "== collecting into $OUT"
grab cmdline.txt 'cat /proc/cmdline'
$A exec-out cat /proc/atags > "$OUT/atags.bin" 2> "$OUT/atags.err" \
    && [ -s "$OUT/atags.bin" ] || { echo "  atags.bin: empty or failed"; falhas=$((falhas + 1)); }
grab version.txt 'cat /proc/version; getprop ro.build.fingerprint'
grab cpuinfo.txt 'cat /proc/cpuinfo'
grab meminfo.txt 'cat /proc/meminfo'
grab iomem.txt 'cat /proc/iomem'
grab interrupts.txt 'cat /proc/interrupts'
grab dmesg.txt 'dmesg'
grab last_kmsg.txt 'cat /proc/last_kmsg'

$A push "$OUT/fbinfo" /data/local/tmp/lt02-fbinfo > /dev/null \
    && grab fbinfo.txt 'chmod 755 /data/local/tmp/lt02-fbinfo && /data/local/tmp/lt02-fbinfo'
grab fb-sysfs.txt 'for f in /sys/class/graphics/fb*/*; do [ -f "$f" ] && echo "$f: $(cat "$f" 2>&1 | head -5)"; done'

grab regulators.txt 'for r in /sys/class/regulator/regulator.*; do echo "$r name=$(cat $r/name) state=$(cat $r/state 2>/dev/null) uV=$(cat $r/microvolts 2>/dev/null) users=$(cat $r/num_users 2>/dev/null)"; done'
grab gpio.txt 'grep -q " /sys/kernel/debug " /proc/mounts || mount -t debugfs debugfs /sys/kernel/debug; cat /sys/kernel/debug/gpio'
grab i2c.txt 'for d in /sys/bus/i2c/devices/*; do echo "$(basename $d) name=$(cat $d/name 2>/dev/null) driver=$(basename $(readlink $d/driver) 2>/dev/null)"; done'
grab sdio-mmc.txt 'for d in /sys/bus/mmc/devices/* /sys/bus/sdio/devices/*; do [ -e "$d" ] && echo "$d type=$(cat $d/type 2>/dev/null) name=$(cat $d/name 2>/dev/null) vendor=$(cat $d/vendor 2>/dev/null) device=$(cat $d/device 2>/dev/null)"; done'
grab platform.txt 'ls /sys/bus/platform/devices/'
grab cpufreq.txt 'for f in /sys/devices/system/cpu/cpu0/cpufreq/*; do [ -f "$f" ] && echo "$f: $(cat $f 2>&1)"; done'
grab backlight.txt 'for f in /sys/class/backlight/*/*; do [ -f "$f" ] && echo "$f: $(cat $f 2>&1)"; done'
grab input.txt 'cat /proc/bus/input/devices'

(cd "$OUT" && sha256sum ./* > SHA256SUMS)
echo "== $(ls "$OUT" | wc -l) files, $falhas with errors"
grep -E '^(smem_start|line_length|bits_per_pixel|simplefb_format)' "$OUT/fbinfo.txt" 2>/dev/null
[ $falhas = 0 ]
