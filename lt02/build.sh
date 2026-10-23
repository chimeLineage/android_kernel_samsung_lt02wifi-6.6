#!/bin/bash
# Builds the SM-T210 (lt02wifi) 6.6 kernel for one bring-up stage:
# allnoconfig + lt02/<stage>.config, the stage init as initramfs, zImage and
# the board DTB. Checks that Kconfig honoured the fragment and that the DTB
# fits the vendor 3.4 kexec layout, then copies the result with SHA256SUMS.
# A stage listed in RAMDISK_STAGES has no init of its own: /init comes from the
# ramdisk of the boot.img (lt02/bootimg.sh RAMDISK=), and the kernel image has
# to end below the address where the Sbl leaves that ramdisk.
# Run it inside machine-lock.
#
# usage: lt02/build.sh [stage]        stage: m1 (default), m2, d1..d8, u1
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
# The Android 10 init of the Lineage 17.1 ramdisk (lt02/ANDROID10.md)
RAMDISK_STAGES=" u1 "
[ -f "$FRAG" ] || { echo "no fragment for stage $STAGE: $FRAG"; exit 2; }
if [[ "$RAMDISK_STAGES" == *" $STAGE "* ]]; then
    [ ! -e "$INIT" ] || { echo "stage $STAGE takes /init from the ramdisk, but $INIT exists"; exit 2; }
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
DTB=pxa986-samsung-lt02wifi.dtb
# The vendor 3.4 machine_kexec() passes r2 = zImage address - 0x8000 + 0x1000
# (KEXEC_ARM_ATAGS_OFFSET): the DTB sits at base + 0x1000 and has to end before
# the zImage at base + 0x8000
DTB_MAX=$((0x7000))
# The Sbl leaves the boot.img ramdisk at 0x01100000 and says so on its command
# line ("initrd=0x01100000,1m", boot66/dump-20261020-1224/atags.bin). The kernel
# runs from physical 0 (all 1 GiB is RAM in the D8 log, so PHYS_OFFSET is 0;
# PAGE_OFFSET 0xc0000000 with VMSPLIT_3G), and an initrd that overlaps the
# kernel image is dropped (reserve_initrd_mem(), init/initramfs.c)
INITRD_PHYS=$((0x01100000))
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
    printf 'CONFIG_INITRAMFS_SOURCE="%s"\n' "$OUT/lt02/initramfs.list" > "$OUT/lt02/initramfs.config"
else
    printf 'CONFIG_INITRAMFS_SOURCE=""\n' > "$OUT/lt02/initramfs.config"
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
"${M[@]}" zImage dtbs

Z=$OUT/arch/arm/boot/zImage
D=$OUT/arch/arm/boot/dts/marvell/$DTB
d=$(stat -c%s "$D")
[ "$d" -le "$DTB_MAX" ] || { echo "DTB has $d bytes, the kexec layout allows $DTB_MAX"; exit 1; }
END=$((0x$(awk '$3 == "_end" { print $1 }' "$OUT/System.map") - PAGE_OFFSET))
if [ -z "$INIT" ] && [ "$END" -gt "$INITRD_PHYS" ]; then
    printf 'kernel ends at 0x%08x, past the ramdisk the Sbl leaves at 0x%08x\n' "$END" "$INITRD_PHYS"
    exit 1
fi
# The decompressor copies the zImage past the decompressed kernel before it runs, and that copy has to end
# below the ramdisk too (lt02/tools/reloc_budget.py)
RELOC=
if [ -z "$INIT" ]; then
    RELOC=$(python3 -I "$K/lt02/tools/reloc_budget.py" "$OUT/arch/arm/boot/Image" "$Z" "$D") \
        || { echo "the zImage relocation passes the ramdisk at 0x01100000: $RELOC"; exit 1; }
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
(cd "$ENTREGA" && sha256sum "${FILES[@]}" > SHA256SUMS)
{
    echo "stage $STAGE, kernel-6.6 $REV, $(date '+%Y-%m-%d %H:%M')"
    echo "zImage $(stat -c%s "$Z") bytes, DTB $d bytes"
    if [ -n "$INIT" ]; then
        printf 'kernel image ends at 0x%08x, init-%s built in\n' "$END" "$STAGE"
    else
        printf 'kernel image ends at 0x%08x, below the Sbl ramdisk at 0x%08x; /init from the boot.img ramdisk\n' \
            "$END" "$INITRD_PHYS"
        echo "zImage relocation: $RELOC (lt02/tools/reloc_budget.py)"
    fi
    echo "clang: $(clang --version | head -1)"
    for f in $FW_LIST; do
        echo "firmware built in: $f $(sha256sum "$FIRMWARE/$f" | cut -c1-12) (from $FIRMWARE)"
    done
} > "$ENTREGA/LEIA.txt"
cat "$ENTREGA/LEIA.txt"
echo "artifacts in $ENTREGA"
