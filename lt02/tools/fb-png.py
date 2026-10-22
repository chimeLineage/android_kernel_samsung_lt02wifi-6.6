#!/usr/bin/env python3
"""A dump of an SM-T210 frame, 1024x600 at 32 bpp, as a PNG.

The bytes are taken as R, G, B, A: the frames Android composes (RGBA_8888,
DRM's ABGR8888), which lt02/tools/drmgrab reads off pxa988-lcd. --bgra takes
them as B, G, R, A, the order of the bootloader's own framebuffer at
0x17000000 (lt02/tools/memdump; "a8r8g8b8" in the board DT). The panel shows
no alpha: the PNG is RGB. --rotate N turns the image N degrees clockwise, to
look at it the way someone holding the tablet upright does (the stock turned
its UI 270 degrees, ro.sf.hwrotation=270). Prints the size, the share of pure
black pixels and the mean colour, so a blank or a stuck frame shows without
opening the image.

usage: lt02/tools/fb-png.py <dump> <out.png> [--bgra] [--rotate 0|90|180|270]
"""
import sys

from PIL import Image

WIDTH, HEIGHT = 1024, 600
ROTATIONS = (0, 90, 180, 270)


def convert(raw, rotate, order='RGBA'):
    if len(raw) != WIDTH * HEIGHT * 4:
        sys.exit(f'fb-png: {len(raw)} bytes, a {WIDTH}x{HEIGHT}x4 dump has {WIDTH * HEIGHT * 4}')
    img = Image.frombuffer('RGBA', (WIDTH, HEIGHT), raw, 'raw', order, 0, 1).convert('RGB')
    # PIL turns counterclockwise
    return img.rotate(-rotate, expand=True) if rotate else img


def stats(img):
    px = list(img.getdata())
    black = sum(1 for p in px if p == (0, 0, 0))
    mean = tuple(sum(p[c] for p in px) // len(px) for c in range(3))
    return black / len(px), mean


def main(argv):
    rotate = 0
    order = 'RGBA'
    files, rest = argv[:2], argv[2:]
    while rest:
        if rest[0] == '--bgra':
            order = 'BGRA'
            rest = rest[1:]
        elif rest[0] == '--rotate' and len(rest) > 1:
            try:
                rotate = int(rest[1])
            except ValueError:
                rotate = -1
            if rotate not in ROTATIONS:
                sys.exit(f'fb-png: --rotate takes 0, 90, 180 or 270, not {rest[1]}')
            rest = rest[2:]
        else:
            sys.exit(__doc__)
    if len(files) != 2:
        sys.exit(__doc__)
    img = convert(open(argv[0], 'rb').read(), rotate, order)
    img.save(argv[1])
    black, mean = stats(img)
    print(f'{argv[1]}: {img.width}x{img.height}, {black:.1%} black, mean RGB {mean}')


if __name__ == '__main__':
    main(sys.argv[1:])
