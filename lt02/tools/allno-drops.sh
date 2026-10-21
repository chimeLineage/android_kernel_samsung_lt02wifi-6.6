#!/bin/bash
# Lists what a stage config lost by starting from allnoconfig (lt02/build.sh):
# builds the same fragment over alldefconfig in a scratch dir and compares it
# with the stage's .config through lt02/tools/config-drops.py. Kconfig only, a
# few seconds; run it inside machine-lock, after lt02/build.sh <stage>.
#
# usage: lt02/tools/allno-drops.sh <stage>
# env:   OUT      the stage's build dir   (default ../kernel-6.6-out/<stage>)
#        SCRATCH  the alldefconfig dir    (default ../kernel-6.6-out/<stage>-alldef)
#        CLANG_DIR                        (default the lineage-24 tree's clang-r547379)
set -euo pipefail
K=$(cd "$(dirname "$0")/../.." && pwd)
STAGE=${1:?usage: lt02/tools/allno-drops.sh <stage>}
OUT=${OUT:-$(cd "$K/.." && pwd)/kernel-6.6-out/$STAGE}
SCRATCH=${SCRATCH:-$(cd "$K/.." && pwd)/kernel-6.6-out/$STAGE-alldef}
CLANG_DIR=${CLANG_DIR:-$HOME/BuildDir/lineage-24/prebuilts/clang/host/linux-x86/clang-r547379/bin}
FRAG=$K/lt02/$STAGE.config
for f in "$FRAG" "$OUT/.config" "$OUT/lt02/initramfs.config"; do
    [ -f "$f" ] || { echo "missing: $f (lt02/build.sh $STAGE first)"; exit 2; }
done
export PATH=$CLANG_DIR:$PATH
M=(make -s -C "$K" O="$SCRATCH" ARCH=arm LLVM=1)
mkdir -p "$SCRATCH"
"${M[@]}" alldefconfig
"$K/scripts/kconfig/merge_config.sh" -m -O "$SCRATCH" "$SCRATCH/.config" "$FRAG" \
    "$OUT/lt02/initramfs.config" > "$SCRATCH/merge.log" 2>&1
"${M[@]}" olddefconfig
python3 -I "$K/lt02/tools/config-drops.py" "$SCRATCH/.config" "$OUT/.config"
