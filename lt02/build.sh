#!/bin/bash
# Builds the SM-T210 (lt02wifi) 6.6 kernel for one bring-up stage:
# allnoconfig + lt02/<stage>.config, the stage init as initramfs, zImage and
# the board DTB. Checks that Kconfig honoured the fragment and that the DTB
# fits the vendor 3.4 kexec layout, then copies the result with SHA256SUMS.
# A stage listed in ROOT_STAGES has no init and no initramfs of its own: the
# kernel mounts the Lineage 17.1 system image as root and runs its /init
# (lt02/tools/pack-u1.sh), and the fragment has to turn initrd support off, so
# the window where the Sbl would leave a boot.img ramdisk ("initrd=0x01100000,1m")
# means nothing to the kernel.
# Run it inside machine-lock.
#
# A stage listed in RAMDISK_STAGES keeps its init out of the kernel: it goes, with
# a 4 MiB filler and /p1-end after it, into ramdisk.cpio.gz for the boot.img
# (lt02/bootimg.sh), the way postmarketOS boots. The Sbl loads the whole ramdisk
# at 0x01100000 but passes "initrd=0x01100000,1m", so the fragment sets
# CONFIG_CMDLINE_INITRD_SIZE, and the decompressed kernel has to end below the
# window.
#
# A stage listed in NOINIT_STAGES (pmos) has no init of its own either: the
# postmarketOS initramfs comes in the boot.img ramdisk, so it keeps initrd
# support, sets CONFIG_CMDLINE_INITRD_SIZE, builds its modules and has the same
# window check as a ramdisk stage (lt02/check-window.py). Its kernel is too large
# for the zImage copy to fit under the window, so it sets
# CONFIG_ARM_ZIMAGE_RELOC_MIN and the decompressor copies itself past the window.
#
# usage: lt02/build.sh [stage]        stage: m1 (default), m2, d1..d8, u1, p1, pmos
# env:   OUT      build dir   (default ../kernel-6.6-out/<stage>)
#        ENTREGA  output dir  (default ~/Arquivo/Android/lt02wifi/boot66/<stage>-<commit>)
#        CLANG_DIR            (default the lineage-24 tree's clang-r547379)
#        FIRMWARE the CONFIG_EXTRA_FIRMWARE files of the fragment, by their names
#                 (default ~/Arquivo/Android/lt02wifi/firmware/linux-firmware)
set -euo pipefail
K=$(cd "$(dirname "$0")/.." && pwd)
STAGE=${1:-m1}
FRAG=$K/lt02/$STAGE.config
INIT=$K/lt02/initramfs/init-$STAGE.c
# The Android 10 init of the Lineage 17.1 system image (lt02/ANDROID10.md)
ROOT_STAGES=" u1 "
RAMDISK_STAGES=" p1 "
RAMDISK=
[[ "$RAMDISK_STAGES" == *" $STAGE "* ]] && RAMDISK=1
NOINIT_STAGES=" pmos "
NOINIT=
[[ "$NOINIT_STAGES" == *" $STAGE "* ]] && NOINIT=1
[ -f "$FRAG" ] || { echo "no fragment for stage $STAGE: $FRAG"; exit 2; }
if [ -n "$NOINIT" ]; then
    [ ! -e "$INIT" ] || { echo "stage $STAGE takes /init from the postmarketOS initramfs, but $INIT exists"; exit 2; }
    grep -q '^CONFIG_CMDLINE_INITRD_SIZE="..*"$' "$FRAG" \
        || { echo "stage $STAGE boots a ramdisk, but $FRAG does not set CONFIG_CMDLINE_INITRD_SIZE"; exit 2; }
    INIT=
elif [[ "$ROOT_STAGES" == *" $STAGE "* ]]; then
    [ ! -e "$INIT" ] || { echo "stage $STAGE takes /init from the system image, but $INIT exists"; exit 2; }
    grep -qx '# CONFIG_BLK_DEV_INITRD is not set' "$FRAG" \
        || { echo "stage $STAGE mounts the system image as root, but $FRAG keeps initrd support"; exit 2; }
    INIT=
else
    [ -f "$INIT" ] || { echo "no init for stage $STAGE: $INIT"; exit 2; }
fi
REV=$(git -C "$K" rev-parse --short=12 HEAD)
git -C "$K" diff --quiet HEAD -- || REV=$REV-dirty
OUT=${OUT:-$(cd "$K/.." && pwd)/kernel-6.6-out/$STAGE}
ENTREGA=${ENTREGA:-$HOME/Arquivo/Android/lt02wifi/boot66/$STAGE-$REV}
CLANG_DIR=${CLANG_DIR:-$HOME/BuildDir/lineage-24/prebuilts/clang/host/linux-x86/clang-r547379/bin}
FIRMWARE=${FIRMWARE:-$HOME/Arquivo/Android/lt02wifi/firmware/linux-firmware}
# The firmware a fragment builds in (CONFIG_EXTRA_FIRMWARE) comes from FIRMWARE, outside the
# tree: every file has to be there before the build starts
FW_LIST=$(sed -n 's/^CONFIG_EXTRA_FIRMWARE="\(.*\)"$/\1/p' "$FRAG")
for f in $FW_LIST; do
    [ -f "$FIRMWARE/$f" ] || { echo "firmware $f not found in $FIRMWARE"; exit 2; }
done
[ -x "$CLANG_DIR/clang" ] || { echo "clang not found: $CLANG_DIR"; exit 2; }
export PATH=$CLANG_DIR:$PATH
M=(make -C "$K" O="$OUT" ARCH=arm LLVM=1 -j"$(nproc)")
# The pmos stage builds the release of the pmaports package, 6.6.143 with no "+" (the package builds from a
# tarball, with no git to mark it), so this kernel finds the modules installed on the tablet; an empty
# LOCALVERSION on the command line is what drops the "+" (scripts/setlocalversion)
[ -z "$NOINIT" ] || M+=(LOCALVERSION=)
DTB=pxa986-samsung-lt02wifi.dtb
# The vendor 3.4 machine_kexec() passes r2 = zImage address - 0x8000 + 0x1000
# (KEXEC_ARM_ATAGS_OFFSET): the DTB sits at base + 0x1000 and has to end before
# the zImage at base + 0x8000
DTB_MAX=$((0x7000))
# The kernel runs from physical 0 (all 1 GiB is RAM in the D8 log, so PHYS_OFFSET
# is 0; PAGE_OFFSET 0xc0000000 with VMSPLIT_3G)
PAGE_OFFSET=$((0xc0000000))

echo "== $STAGE at $REV, out $OUT"
mkdir -p "$OUT/lt02"
rm -f "$OUT/lt02/init"
if [ -n "$INIT" ]; then
    clang --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding -fno-stack-protector \
        -fno-pic -nostdlib -static -fuse-ld=lld -Wl,-e,_start -Wall -Wextra -Werror \
        -o "$OUT/lt02/init" "$INIT"
    cat > "$OUT/lt02/initramfs.list" <<EOF
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
nod /dev/kmsg 0600 0 0 c 1 11
dir /proc 0755 0 0
dir /sys 0755 0 0
file /init $OUT/lt02/init 0755 0 0
EOF
    if [ -n "$RAMDISK" ]; then
        grep -q '^CONFIG_CMDLINE_INITRD_SIZE="..*"$' "$FRAG" \
            || { echo "stage $STAGE boots a ramdisk, but $FRAG does not set CONFIG_CMDLINE_INITRD_SIZE"; exit 2; }
        # the init goes to the boot.img ramdisk, not into the kernel
        python3 -c 'import random, sys; sys.stdout.buffer.write(random.Random(1).randbytes(4194304))' \
            > "$OUT/lt02/p1-filler"
        echo 4194304 > "$OUT/lt02/p1-end"
        { cat "$OUT/lt02/initramfs.list"
          echo "file /p1-filler $OUT/lt02/p1-filler 0644 0 0"
          echo "file /p1-end $OUT/lt02/p1-end 0644 0 0"; } > "$OUT/lt02/ramdisk.list"
        : > "$OUT/lt02/initramfs.config"
    else
        printf 'CONFIG_INITRAMFS_SOURCE="%s"\n' "$OUT/lt02/initramfs.list" > "$OUT/lt02/initramfs.config"
    fi
else
    # no initrd support, so no INITRAMFS_SOURCE to set
    : > "$OUT/lt02/initramfs.config"
fi

if [ -n "$FW_LIST" ]; then
    printf 'CONFIG_EXTRA_FIRMWARE_DIR="%s"\n' "$FIRMWARE" > "$OUT/lt02/firmware.config"
else
    : > "$OUT/lt02/firmware.config"
fi

"${M[@]}" allnoconfig
"$K/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" "$FRAG" "$OUT/lt02/initramfs.config" \
    "$OUT/lt02/firmware.config"
"${M[@]}" olddefconfig
python3 "$K/lt02/check-config.py" "$OUT/.config" "$FRAG" "$OUT/lt02/initramfs.config" "$OUT/lt02/firmware.config"
if grep -qx 'CONFIG_MODULES=y' "$OUT/.config"; then
    "${M[@]}" zImage dtbs modules
else
    "${M[@]}" zImage dtbs
fi

Z=$OUT/arch/arm/boot/zImage
D=$OUT/arch/arm/boot/dts/marvell/$DTB
d=$(stat -c%s "$D")
[ "$d" -le "$DTB_MAX" ] || { echo "DTB has $d bytes, the kexec layout allows $DTB_MAX"; exit 1; }
END=$((0x$(awk '$3 == "_end" { print $1 }' "$OUT/System.map") - PAGE_OFFSET))
if [ -n "$RAMDISK" ] || [ -n "$NOINIT" ]; then
    # The decompressor copies the zImage past the end of the decompressed image
    # when they overlap; neither may land on the ramdisk (23/10, lt02/ANDROID10.md)
    JANELA=$(python3 "$K/lt02/check-window.py" "$OUT/System.map" "$OUT/.config" "$Z" "$D") \
        || { echo "$JANELA"; exit 1; }
    echo "$JANELA"
    [ -z "$RAMDISK" ] || "$OUT/usr/gen_init_cpio" "$OUT/lt02/ramdisk.list" | gzip -9 -n > "$OUT/lt02/ramdisk.cpio.gz"
fi

mkdir -p "$ENTREGA"
cp "$Z" "$ENTREGA/zImage"
cp "$D" "$ENTREGA/$DTB"
cp "$OUT/.config" "$ENTREGA/config"
FILES=(zImage "$DTB" config)
if [ -n "$INIT" ]; then
    cp "$OUT/lt02/init" "$ENTREGA/init-$STAGE"
    FILES+=("init-$STAGE")
fi
if [ -n "$RAMDISK" ]; then
    cp "$OUT/lt02/ramdisk.cpio.gz" "$ENTREGA/ramdisk.cpio.gz"
    FILES+=(ramdisk.cpio.gz)
fi
(cd "$ENTREGA" && sha256sum "${FILES[@]}" > SHA256SUMS)
{
    echo "stage $STAGE, kernel-6.6 $REV, $(date '+%Y-%m-%d %H:%M')"
    echo "zImage $(stat -c%s "$Z") bytes, DTB $d bytes"
    if [ -n "$NOINIT" ]; then
        echo "$JANELA"
        echo "$(find "$OUT" -name '*.ko' | wc -l) modules, no init: the postmarketOS initramfs comes in the boot.img"
    elif [ -n "$RAMDISK" ]; then
        printf 'kernel image ends at 0x%08x, init-%s in ramdisk.cpio.gz (%s bytes) for the boot.img\n' \
            "$END" "$STAGE" "$(stat -c%s "$OUT/lt02/ramdisk.cpio.gz")"
    elif [ -n "$INIT" ]; then
        printf 'kernel image ends at 0x%08x, init-%s built in\n' "$END" "$STAGE"
    else
        printf 'kernel image ends at 0x%08x, no initramfs: /init from the system image (lt02/tools/pack-u1.sh)\n' \
            "$END"
    fi
    echo "clang: $(clang --version | head -1)"
    for f in $FW_LIST; do
        echo "firmware built in: $f $(sha256sum "$FIRMWARE/$f" | cut -c1-12) (from $FIRMWARE)"
    done
} > "$ENTREGA/LEIA.txt"
cat "$ENTREGA/LEIA.txt"
echo "artifacts in $ENTREGA"
