#!/usr/bin/env python3
"""Checks that the decompressor leaves the Samsung Sbl's ramdisk alone.

The Sbl of the SM-T210 loads the zImage low in RAM and the boot.img ramdisk at 0x01100000, whatever
the boot.img header says, and passes "initrd=0x01100000,1m" (the size CONFIG_CMDLINE_INITRD_SIZE
replaces). The zImage overlaps the place its kernel decompresses to (0x8000), so the decompressor
first copies itself, with the appended DTB, past the end of the decompressed kernel: on 23/10 that
copy overwrote the ramdisk (lt02/ANDROID10.md). Two layouts keep the ramdisk whole:

  CONFIG_ARM_ZIMAGE_RELOC_MIN unset or 0: the kernel (to _end), the zImage copy and the DTB all end
      before 0x01100000;
  CONFIG_ARM_ZIMAGE_RELOC_MIN set: the copy goes to that offset, which has to be past the window
      (0x01100000 + CONFIG_CMDLINE_INITRD_SIZE); the kernel alone ends before 0x01100000; the copy,
      with the decompressor's stack, heap and the DTB work space after it, ends before the lowest
      reserved-memory region of the board DT (cp@6000000).

usage: check-window.py SYSTEM_MAP CONFIG ZIMAGE DTB
prints the layout in one line; exit 1 when the ramdisk would be overwritten, 2 on bad input
"""
import os
import re
import sys

PAGE_OFFSET = 0xc0000000
WINDOW = 0x01100000
RESERVED = 0x06000000
# After the relocated zImage: the decompressor's .bss, 4 KiB stack and 64 KiB heap, and the DTB work
# space of ARM_ATAG_DTB_COMPAT (1.5 times the DTB, clamped to 1 MiB, arch/arm/boot/compressed/head.S)
COPY_SLACK = 0x00200000


def die(msg):
    print(f'check-window: {msg}', file=sys.stderr)
    sys.exit(2)


def memparse(s):
    m = re.fullmatch(r'(\d+|0x[0-9a-fA-F]+)([kKmMgG]?)', s)
    if not m:
        die(f'size not understood: {s!r}')
    return int(m.group(1), 0) << {'': 0, 'k': 10, 'm': 20, 'g': 30}[m.group(2).lower()]


def main(argv):
    if len(argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    system_map, config, zimage, dtb = argv[1:]
    ends = [line.split()[0] for line in open(system_map) if line.split()[2:3] == ['_end']]
    if len(ends) != 1:
        die(f'{len(ends)} _end symbols in {system_map}')
    end = int(ends[0], 16) - PAGE_OFFSET
    cfg = dict(re.findall(r'^CONFIG_(\w+)=(.*)$', open(config).read(), re.M))
    size = cfg.get('CMDLINE_INITRD_SIZE', '""').strip('"')
    if not size:
        die(f'{config} does not set CONFIG_CMDLINE_INITRD_SIZE, the ramdisk would be cut at 1m')
    window_end = WINDOW + memparse(size)
    reloc = int(cfg.get('ARM_ZIMAGE_RELOC_MIN', '0'), 16)
    copy = os.path.getsize(zimage) + os.path.getsize(dtb)
    if not reloc:
        top = end + copy
        print(f'kernel ends at 0x{end:08x}, zImage copy and DTB at 0x{top:08x}, ramdisk window at 0x{WINDOW:08x}')
        if top >= WINDOW:
            print(f'kernel, zImage copy and DTB end at 0x{top:08x}, inside the ramdisk window at 0x{WINDOW:08x}')
            return 1
        return 0
    top = reloc + copy + COPY_SLACK
    print(f'kernel ends at 0x{end:08x}, ramdisk window 0x{WINDOW:08x}-0x{window_end:08x}, '
          f'zImage copy and DTB from 0x{reloc:08x} to 0x{top:08x} (with the decompressor work space)')
    bad = 0
    if end >= WINDOW:
        print(f'the kernel ends at 0x{end:08x}, inside the ramdisk window at 0x{WINDOW:08x}')
        bad = 1
    if reloc < window_end:
        print(f'CONFIG_ARM_ZIMAGE_RELOC_MIN 0x{reloc:08x} is inside the ramdisk window, which ends at 0x{window_end:08x}')
        bad = 1
    if top > RESERVED:
        print(f'the zImage copy ends at 0x{top:08x}, past the reserved memory at 0x{RESERVED:08x}')
        bad = 1
    return bad


if __name__ == '__main__':
    sys.exit(main(sys.argv))
