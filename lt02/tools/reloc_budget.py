#!/usr/bin/env python3
"""Does the zImage decompressor of a ramdisk stage stay clear of the ramdisk?

The Sbl of the SM-T210 puts the zImage low, inside the region the decompressed
kernel will take (it ignores the 0x10008000 of the boot.img header), so the
decompressor first copies itself past the end of the decompressed kernel
(arch/arm/boot/compressed/head.S, "Relocate ourselves past the end of the
decompressed kernel"): the zImage, the appended DTB and its own stack and
malloc space go to TEXT_OFFSET + the Image size. The Sbl leaves the boot.img
ramdisk at 0x01100000; when that copy reaches it, the ramdisk is overwritten
(u1-655b2be2b406-dirty in gzip, 23/10: "Initramfs unpacking failed: invalid
magic") or the relocated DTB lands in it ("INITRD ... overlaps in-use memory
region", the same kernel in XZ).

  end = 0x8000 + Image + 512 (relocation code, 256-byte rounding) + zImage
        + DTB + 8 KiB (the ATAGs folded into the DTB) + 4 KiB (stack)
        + 64 KiB (MALLOC_SIZE) + 4 KiB (the decompressor's bss)

usage: reloc_budget.py <Image> <zImage> <dtb>
Prints "end 0x... margin N" and exits 1 when the end passes 0x01100000.
"""
import os
import sys

TEXT_OFFSET = 0x8000
INITRD = 0x01100000
SLACK = 512 + 8192 + 4096 + 65536 + 4096


def end(image, zimage, dtb):
    return TEXT_OFFSET + image + zimage + dtb + SLACK


def main():
    if len(sys.argv) != 4:
        print(__doc__.strip().split('\n\n')[-1], file=sys.stderr)
        return 2
    sizes = [os.path.getsize(p) for p in sys.argv[1:]]
    e = end(*sizes)
    print(f'end 0x{e:08x} margin {INITRD - e}')
    return 0 if e <= INITRD else 1


if __name__ == '__main__':
    sys.exit(main())
