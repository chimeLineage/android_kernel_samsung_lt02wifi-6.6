#!/bin/bash
# Builds the SM-T210 (lt02wifi) 6.6 kernel for one bring-up stage:
# allnoconfig + lt02/<stage>.config, the stage init as initramfs, zImage and
# the board DTB. Checks that Kconfig honoured the fragment and that the DTB
# fits the vendor 3.4 kexec layout, then copies the result with SHA256SUMS.
# Run it inside machine-lock.
#
# usage: lt02/build.sh [stage]        stage: m1 (default) or m2 (clock driver)
# env:   OUT      build dir   (default ../kernel-6.6-out/<stage>)
#        ENTREGA  output dir  (default ~/Arquivo/Android/lt02wifi/boot66/<stage>-<commit>)
#        CLANG_DIR            (default the lineage-24 tree's clang-r547379)
set -euo pipefail
K=$(cd "$(dirname "$0")/.." && pwd)
STAGE=${1:-m1}
FRAG=$K/lt02/$STAGE.config
INIT=$K/lt02/initramfs/init-$STAGE.c
[ -f "$FRAG" ] || { echo "no fragment for stage $STAGE: $FRAG"; exit 2; }
[ -f "$INIT" ] || { echo "no init for stage $STAGE: $INIT"; exit 2; }
REV=$(git -C "$K" rev-parse --short=12 HEAD)
git -C "$K" diff --quiet HEAD -- || REV=$REV-dirty
OUT=${OUT:-$(cd "$K/.." && pwd)/kernel-6.6-out/$STAGE}
ENTREGA=${ENTREGA:-$HOME/Arquivo/Android/lt02wifi/boot66/$STAGE-$REV}
CLANG_DIR=${CLANG_DIR:-$HOME/BuildDir/lineage-24/prebuilts/clang/host/linux-x86/clang-r547379/bin}
[ -x "$CLANG_DIR/clang" ] || { echo "clang not found: $CLANG_DIR"; exit 2; }
export PATH=$CLANG_DIR:$PATH
M=(make -C "$K" O="$OUT" ARCH=arm LLVM=1 -j"$(nproc)")
DTB=pxa986-samsung-lt02wifi.dtb
# The vendor 3.4 machine_kexec() passes r2 = zImage address - 0x8000 + 0x1000
# (KEXEC_ARM_ATAGS_OFFSET): the DTB sits at base + 0x1000 and has to end before
# the zImage at base + 0x8000
DTB_MAX=$((0x7000))

echo "== $STAGE at $REV, out $OUT"
mkdir -p "$OUT/lt02"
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

"${M[@]}" allnoconfig
"$K/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" "$FRAG" "$OUT/lt02/initramfs.config"
"${M[@]}" olddefconfig
python3 "$K/lt02/check-config.py" "$OUT/.config" "$FRAG" "$OUT/lt02/initramfs.config"
"${M[@]}" zImage dtbs

Z=$OUT/arch/arm/boot/zImage
D=$OUT/arch/arm/boot/dts/marvell/$DTB
d=$(stat -c%s "$D")
[ "$d" -le "$DTB_MAX" ] || { echo "DTB has $d bytes, the kexec layout allows $DTB_MAX"; exit 1; }

mkdir -p "$ENTREGA"
cp "$Z" "$ENTREGA/zImage"
cp "$D" "$ENTREGA/$DTB"
cp "$OUT/.config" "$ENTREGA/config"
cp "$OUT/lt02/init" "$ENTREGA/init-$STAGE"
(cd "$ENTREGA" && sha256sum zImage "$DTB" config "init-$STAGE" > SHA256SUMS)
{
    echo "stage $STAGE, kernel-6.6 $REV, $(date '+%Y-%m-%d %H:%M')"
    echo "zImage $(stat -c%s "$Z") bytes, DTB $d bytes"
    echo "clang: $(clang --version | head -1)"
} > "$ENTREGA/LEIA.txt"
cat "$ENTREGA/LEIA.txt"
echo "artifacts in $ENTREGA"
