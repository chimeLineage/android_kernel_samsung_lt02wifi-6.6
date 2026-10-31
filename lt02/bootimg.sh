#!/bin/bash
# Packs a bring-up stage for the bootloader of the SM-T210 (the Samsung Sbl),
# into the stage's output dir:
#   zImage-dtb     the zImage with the board DTB appended (CONFIG_ARM_APPENDED_DTB;
#                  the Sbl passes ATAGs, folded in by CONFIG_ARM_ATAG_DTB_COMPAT).
#                  The Sbl ignores the boot.img command line, so EXTRA_BOOTARGS go
#                  into /chosen/bootargs of this copy of the DTB instead
#   boot.img       Android boot image v0 with the load addresses and page size
#                  read from the Lineage 17.1 boot.img the Sbl boots (BOOT171),
#                  the stage's ramdisk.cpio.gz or an empty one, and, for whoever reads the header, the final
#                  bootargs as command line. At most the size of the KERNEL partition
#   <stage>.zip    TWRP zip that writes boot.img to the KERNEL partition
#   volta-17.1.zip TWRP zip that writes BOOT171 back
# and appends them to SHA256SUMS.
#
# The ramdisk: whatever the header says, the Sbl leaves it at 0x01100000 and
# passes "initrd=0x01100000,1m" (boot66/dump-20261020-1224/atags.bin). The
# bring-up stages carry their init in a built-in initramfs, and U1 mounts the
# 17.1 system image as root with initrd support off (lt02/tools/pack-u1.sh): their
# boot.img gets an empty archive. A stage that boots from the ramdisk, as
# postmarketOS does (P1), leaves ramdisk.cpio.gz in its dir (lt02/build.sh) and
# sets CONFIG_CMDLINE_INITRD_SIZE, since the Sbl loads all of it but says 1m.
#
# usage: lt02/bootimg.sh <stage output dir>   (the ENTREGA of lt02/build.sh)
# env:   ZIP171     17.1 zip, for the TWRP update-binary (default the enxuto build of 25/10 in builds/)
#        BOOT171    17.1 boot.img     (default the one inside ZIP171, extracted to the stage dir)
#        MKBOOTIMG  mkbootimg.py      (default the 17.1 tree's system/core/mkbootimg)
#        DTC        dtc               (default the lineage-24 tree's prebuilt)
#        EXTRA_BOOTARGS  appended to the DT bootargs (an experiment without a rebuild)
set -euo pipefail
K=$(cd "$(dirname "$0")/.." && pwd)
E=${1:?usage: lt02/bootimg.sh <stage output dir>}
L=$HOME/Arquivo/Android/lt02wifi
ZIP171=${ZIP171:-$L/builds/lineage-17.1-20261025-lt02wifi-enxuto.zip}
if [ -z "${BOOT171:-}" ]; then
    BOOT171=$E/boot-17.1.img
    [ -f "$ZIP171" ] && unzip -p "$ZIP171" boot.img > "$BOOT171"
fi
MKBOOTIMG=${MKBOOTIMG:-$L/src/lineage-17.1/system/core/mkbootimg/mkbootimg.py}
DTC=${DTC:-$HOME/BuildDir/lineage-24/prebuilts/misc/linux-x86/dtc/dtc}
EXTRA_BOOTARGS=${EXTRA_BOOTARGS:-}
DTB=pxa986-samsung-lt02wifi.dtb
KERNEL_PART=/dev/block/platform/sdhci-pxav3.2/by-name/KERNEL
# mmcblk0p9, 12288 blocks of 1 KiB (boot66/emmc-34-twrp.txt:12)
KERNEL_PART_BYTES=12582912

[ -z "${RAMDISK:-}" ] || {
    echo "RAMDISK is gone: no stage boots a boot.img ramdisk (U1 mounts the system image as root)"; exit 2; }
for f in "$E/zImage" "$E/$DTB" "$BOOT171" "$ZIP171" "$MKBOOTIMG" "$DTC"; do
    [ -f "$f" ] || { echo "missing: $f"; exit 2; }
done
STAGE=$(basename "$E")

cp "$E/$DTB" "$E/appended.dtb"
if [ -n "$EXTRA_BOOTARGS" ]; then
    "$DTC" -q -I dtb -O dts -o "$E/appended.dts" "$E/$DTB"
    python3 -I - "$E/appended.dts" "$EXTRA_BOOTARGS" <<'PY'
import re, sys
p, extra = sys.argv[1], sys.argv[2]
s = open(p).read()
s, n = re.subn(r'(bootargs = ")([^"]*)(";)', lambda m: m.group(1) + m.group(2) + ' ' + extra + m.group(3), s)
if n != 1:
    sys.exit(f'{p}: {n} bootargs properties, expected 1')
open(p, 'w').write(s)
PY
    "$DTC" -q -I dts -O dtb -o "$E/appended.dtb" "$E/appended.dts"
fi
BOOTARGS=$("$DTC" -q -I dtb -O dts "$E/appended.dtb" | sed -n 's/.*bootargs = "\(.*\)";/\1/p')
[ -n "$BOOTARGS" ] || { echo "no bootargs in $E/appended.dtb"; exit 1; }
cat "$E/zImage" "$E/appended.dtb" > "$E/zImage-dtb"

python3 -I - "$BOOT171" "$E" <<'PY'
import gzip, struct, sys
ref, out = sys.argv[1], sys.argv[2]
h = open(ref, 'rb').read(1648)
if h[:8] != b'ANDROID!':
    sys.exit(f'{ref}: not an Android boot image')
(_, kaddr, _, raddr, _, saddr, taddr, page, hver) = struct.unpack('<9I', h[8:44])
if hver != 0:
    sys.exit(f'{ref}: boot image header v{hver}, expected v0')
base = kaddr - 0x8000
# One line per value, for the shell; relative offsets as mkbootimg takes them
open(f'{out}/bootimg.args', 'w').write('\n'.join([
    '--base', hex(base), '--kernel_offset', hex(kaddr - base),
    '--ramdisk_offset', hex(raddr - base), '--second_offset', hex(saddr - base),
    '--tags_offset', hex(taddr - base), '--pagesize', str(page), '--header_version', '0']) + '\n')
# Empty newc cpio: the trailer only, gzip with a fixed mtime
name = b'TRAILER!!!\0'
hdr = b'070701' + b''.join(b'%08X' % v for v in (0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, len(name), 0))
rec = hdr + name
rec += b'\0' * (-len(rec) % 4)
rec += b'\0' * (-len(rec) % 512)
open(f'{out}/ramdisk-empty.cpio.gz', 'wb').write(gzip.compress(rec, mtime=0))
PY
RD=$E/ramdisk-empty.cpio.gz
RDNOTE="empty ramdisk"
if [ -f "$E/ramdisk.cpio.gz" ]; then
    RD=$E/ramdisk.cpio.gz
    RDNOTE="ramdisk.cpio.gz ($(stat -c%s "$RD") bytes)"
fi
mapfile -t ARGS < "$E/bootimg.args"
python3 -I "$MKBOOTIMG" --kernel "$E/zImage-dtb" --ramdisk "$RD" \
    "${ARGS[@]}" --cmdline "$BOOTARGS" -o "$E/boot.img"
b=$(stat -c%s "$E/boot.img")
[ "$b" -le "$KERNEL_PART_BYTES" ] || {
    echo "boot.img has $b bytes, the KERNEL partition $KERNEL_PART_BYTES"; rm -f "$E/boot.img"; exit 1; }

python3 -I - "$ZIP171" "$E" "$STAGE" "$BOOT171" "$KERNEL_PART" <<'PY'
import re, sys, zipfile
zip171, out, stage, boot171, part = sys.argv[1:]
z = zipfile.ZipFile(zip171)
binary = z.read('META-INF/com/google/android/update-binary')
script171 = z.read('META-INF/com/google/android/updater-script').decode()
m = re.search(r'^assert\(getprop\("ro\.product\.device"\).*?\);$', script171, re.M | re.S)
if not m:
    sys.exit(f'{zip171}: no device assert in the updater-script')
def pack(path, title, boot):
    script = '\n'.join([m.group(0), f'ui_print("{title}");',
                        f'package_extract_file("boot.img", "{part}");',
                        'ui_print("boot gravado");', ''])
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as w:
        for name, data in (('META-INF/com/google/android/update-binary', binary),
                           ('META-INF/com/google/android/updater-script', script.encode()),
                           ('boot.img', open(boot, 'rb').read())):
            info = zipfile.ZipInfo(name, (2009, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            w.writestr(info, data)
pack(f'{out}/{stage}.zip', f'SM-T210: {stage}, kernel 6.6, no boot', f'{out}/boot.img')
pack(f'{out}/volta-17.1.zip', 'SM-T210: boot do Lineage 17.1 de volta', boot171)
PY

# ramdisk.cpio.gz is in SHA256SUMS already (lt02/build.sh)
(cd "$E" && sha256sum zImage-dtb $([ "$RD" = "$E/ramdisk.cpio.gz" ] || basename "$RD") boot.img "$STAGE.zip" \
    volta-17.1.zip >> SHA256SUMS)
echo "== $E: boot.img $b bytes, $RDNOTE, bootargs \"$BOOTARGS\", $STAGE.zip, volta-17.1.zip"
