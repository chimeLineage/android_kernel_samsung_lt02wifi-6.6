#!/bin/bash
# Packs a bring-up stage for the bootloader of the SM-T210 (the Samsung Sbl),
# into the stage's output dir:
#   zImage-dtb     the zImage with the board DTB appended (CONFIG_ARM_APPENDED_DTB;
#                  the Sbl passes ATAGs, folded in by CONFIG_ARM_ATAG_DTB_COMPAT).
#                  The Sbl ignores the boot.img command line, so EXTRA_BOOTARGS go
#                  into /chosen/bootargs of this copy of the DTB instead
#   boot.img       Android boot image v0 with the load addresses and page size
#                  read from the Lineage 17.1 boot.img the Sbl boots (BOOT171),
#                  an empty ramdisk (the kernel carries its own initramfs) or the
#                  RAMDISK given, and, for whoever reads the header, the final
#                  bootargs as command line. At most the size of the KERNEL partition
#   <stage>.zip    TWRP zip that writes boot.img to the KERNEL partition
#   volta-17.1.zip TWRP zip that writes BOOT171 back
# and appends them to SHA256SUMS.
#
# The ramdisk: whatever the header says, the Sbl leaves it at 0x01100000 and
# passes "initrd=0x01100000,1m" (boot66/dump-20261020-1224/atags.bin); the vendor
# 3.4 reads 5 MiB there instead (CONFIG_CMDLINE_INITRD_SIZE_OVERRIDE, arch/arm/
# mm/init.c:41-56), the 6.6 reads the 1 MiB it is told. So a RAMDISK has to fit
# in 1 MiB, and goes in padded with zeros to exactly 1 MiB: the kernel skips
# zeros between archives (init/initramfs.c:524), so the window holds nothing it
# could take for a broken archive.
#
# usage: lt02/bootimg.sh <stage output dir>   (the ENTREGA of lt02/build.sh)
# env:   BOOT171    17.1 boot.img     (default boot17/b13/boot.img)
#        ZIP171     17.1 zip, for the TWRP update-binary (default boot17/b13/lineage-17.1-b13.zip)
#        MKBOOTIMG  mkbootimg.py      (default the 17.1 tree's system/core/mkbootimg)
#        DTC        dtc               (default the lineage-24 tree's prebuilt)
#        EXTRA_BOOTARGS  appended to the DT bootargs (an experiment without a rebuild)
#        RAMDISK    gzip newc cpio with an /init, for a stage without an init of
#                   its own (lt02/build.sh RAMDISK_STAGES), such as the 17.1 ramdisk
set -euo pipefail
K=$(cd "$(dirname "$0")/.." && pwd)
E=${1:?usage: lt02/bootimg.sh <stage output dir>}
L=$HOME/Arquivo/Android/lt02wifi
BOOT171=${BOOT171:-$L/boot17/b13/boot.img}
ZIP171=${ZIP171:-$L/boot17/b13/lineage-17.1-b13.zip}
MKBOOTIMG=${MKBOOTIMG:-$L/src/lineage-17.1/system/core/mkbootimg/mkbootimg.py}
DTC=${DTC:-$HOME/BuildDir/lineage-24/prebuilts/misc/linux-x86/dtc/dtc}
EXTRA_BOOTARGS=${EXTRA_BOOTARGS:-}
RAMDISK=${RAMDISK:-}
DTB=pxa986-samsung-lt02wifi.dtb
KERNEL_PART=/dev/block/platform/sdhci-pxav3.2/by-name/KERNEL
# mmcblk0p9, 12288 blocks of 1 KiB (boot66/emmc-34-twrp.txt:12)
KERNEL_PART_BYTES=12582912
# "initrd=0x01100000,1m" of the Sbl
INITRD_WINDOW=$((0x100000))

for f in "$E/zImage" "$E/$DTB" "$BOOT171" "$ZIP171" "$MKBOOTIMG" "$DTC" ${RAMDISK:+"$RAMDISK"}; do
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
if [ -n "$RAMDISK" ]; then
    RD=$E/ramdisk.cpio.gz
    python3 -I - "$RAMDISK" "$RD" "$INITRD_WINDOW" <<'PY'
import gzip, sys, zlib
src, out, window = sys.argv[1], sys.argv[2], int(sys.argv[3])
data = open(src, 'rb').read()
if data[:2] != b'\x1f\x8b':
    sys.exit(f'RAMDISK {src}: not gzip')
if len(data) > window:
    sys.exit(f'RAMDISK {src}: {len(data)} bytes, the Sbl gives the kernel {window} '
             f'(initrd=0x01100000,1m) and the 6.6 has no size override')
try:
    cpio = gzip.decompress(data)
except (OSError, EOFError, zlib.error) as e:
    sys.exit(f'RAMDISK {src}: gzip does not decompress: {e}')
names, o = [], 0
while True:
    if cpio[o:o + 6] not in (b'070701', b'070702'):
        sys.exit(f'RAMDISK {src}: no newc cpio header at offset {o}')
    namesize, filesize = int(cpio[o + 94:o + 102], 16), int(cpio[o + 54:o + 62], 16)
    name = cpio[o + 110:o + 110 + namesize - 1].decode()
    if name == 'TRAILER!!!':
        break
    names.append(name[2:] if name.startswith('./') else name)
    o += 110 + namesize
    o += -o % 4
    o += filesize + (-filesize % 4)
if 'init' not in names:
    sys.exit(f'RAMDISK {src}: no /init in the archive')
open(out, 'wb').write(data + b'\0' * (window - len(data)))
print(f'ramdisk {src}: {len(data)} bytes, {len(names)} entries, padded to {window}')
PY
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

(cd "$E" && sha256sum zImage-dtb $(basename "$RD") boot.img "$STAGE.zip" volta-17.1.zip >> SHA256SUMS)
echo "== $E: boot.img $b bytes, ramdisk $(basename "$RD")${RAMDISK:+ from $RAMDISK}, bootargs \"$BOOTARGS\", $STAGE.zip, volta-17.1.zip"
