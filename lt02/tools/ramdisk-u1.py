#!/usr/bin/env python3
"""The Lineage 17.1 boot ramdisk, made fit for the 6.6 kernel (stage U1).

The 17.1 ramdisk holds the first stage init and fstab.pxa988, whose SYSTEM
entry (first_stage_mount) that init mounts before it pivots into the system
image. The fstab names the partitions by /dev/block/platform/sdhci-pxav3.2/
by-name/, the platform device name of the eMMC host on the 3.4. On the 6.6 the
host is soc/d4200000.axi/d4281000.mmc (a DT node), so those links never appear;
with androidboot.boot_devices= naming that path, the 17.1 ueventd links every
eMMC partition under /dev/block/by-name/ (system/core/init/devices.cpp,
GetBlockDeviceSymlinks). This rewrites the fstab to those links and keeps every
other byte of the archive: entry order, modes, owners, times.

Reads the ramdisk out of an Android boot image v0 (the 17.1 boot.img), writes a
gzip newc cpio for lt02/bootimg.sh RAMDISK=. Fails, writing nothing, when the
fstab is missing, names no partition by the old path, or keeps one after the
rewrite outside a comment, or when the archive holds a hard link (newc keeps the data on the last
link only, which this does not rebuild).

usage: lt02/tools/ramdisk-u1.py <17.1 boot.img> <out ramdisk.gz>
"""
import gzip
import struct
import sys

FSTAB = 'fstab.pxa988'
OLD = b'/dev/block/platform/sdhci-pxav3.2/by-name/'
NEW = b'/dev/block/by-name/'
NEWC = b'070701'
TRAILER = 'TRAILER!!!'


def die(msg):
    sys.exit(f'ramdisk-u1: {msg}')


def boot_ramdisk(img):
    if img[:8] != b'ANDROID!':
        die('not an Android boot image')
    kernel_size, _, ramdisk_size, _, _, _, _, page = struct.unpack_from('<8I', img, 8)
    off = page + (kernel_size + page - 1) // page * page
    rd = img[off:off + ramdisk_size]
    if len(rd) != ramdisk_size:
        die(f'boot image cut short: ramdisk of {ramdisk_size} bytes at {off}')
    return rd


def pad4(n):
    return (4 - n % 4) % 4


def read_newc(data):
    """[(fields, name, body)] up to and without the trailer"""
    out, o = [], 0
    while True:
        if data[o:o + 6] != NEWC:
            die(f'no newc header at offset {o}')
        fields = [int(data[o + 6 + 8 * i:o + 14 + 8 * i], 16) for i in range(13)]
        namesize, filesize = fields[11], fields[6]
        o += 110
        name = data[o:o + namesize - 1].decode()
        o += namesize + pad4(110 + namesize)
        body = data[o:o + filesize]
        o += filesize + pad4(filesize)
        if name == TRAILER:
            return out
        mode, nlink = fields[1], fields[4]
        if mode & 0o170000 == 0o100000 and nlink > 1:
            die(f'{name}: hard link ({nlink} names), not supported')
        out.append((fields, name, body))


def write_newc(entries):
    parts = []
    for fields, name, body in entries + [([0] * 13, TRAILER, b'')]:
        fields = list(fields)
        if name == TRAILER:
            fields[4] = 1
        fields[6] = len(body)
        fields[11] = len(name) + 1
        head = NEWC + b''.join(b'%08X' % f for f in fields) + name.encode() + b'\0'
        parts += [head, b'\0' * pad4(len(head)), body, b'\0' * pad4(len(body))]
    return b''.join(parts)


def main():
    if len(sys.argv) != 3:
        die('usage: ramdisk-u1.py <17.1 boot.img> <out ramdisk.gz>')
    src, dst = sys.argv[1:]
    with open(src, 'rb') as f:
        rd = boot_ramdisk(f.read())
    try:
        entries = read_newc(gzip.decompress(rd))
    except (OSError, EOFError) as e:
        die(f'ramdisk does not decompress: {e}')
    hits = [i for i, (_, name, _) in enumerate(entries) if name == FSTAB]
    if not hits:
        die(f'no {FSTAB} in the ramdisk')
    i = hits[0]
    fields, name, body = entries[i]
    n = body.count(OLD)
    if n == 0:
        die(f'{FSTAB} names no partition by {OLD.decode()}')
    body = body.replace(OLD, NEW)
    left = [l for l in body.decode().splitlines() if 'sdhci-pxav3.2' in l and not l.lstrip().startswith('#')]
    if left:
        die(f'{FSTAB} still names sdhci-pxav3.2 after the rewrite: {left[0]}')
    entries[i] = (fields, name, body)
    out = gzip.compress(write_newc(entries), compresslevel=9, mtime=0)
    with open(dst, 'wb') as f:
        f.write(out)
    print(f'{dst}: {len(entries)} entries, {FSTAB}: {n} paths to {NEW.decode()}, '
          f'{len(out)} bytes gzip')


if __name__ == '__main__':
    main()
