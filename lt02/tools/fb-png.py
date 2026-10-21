#!/usr/bin/env python3
"""A dump of the SM-T210 framebuffer (lt02/tools/memdump) as a PNG.

The panel scans 1024x600, 32 bpp, red in the low byte ("a8b8g8r8" in the
board DT, framebuffer@17000000), so the bytes run R, G, B, A. The panel shows
no alpha: the PNG is RGB. --rotate N turns the image N degrees clockwise, to
look at it the way someone holding the tablet upright does (the stock turned
its UI 270 degrees, ro.sf.hwrotation=270). Prints the size, the share of pure
black pixels and the mean colour, so a blank or a stuck frame shows without
opening the image.

usage: lt02/tools/fb-png.py <dump> <out.png> [--rotate 0|90|180|270]
"""
import sys

from PIL import Image

WIDTH, HEIGHT = 1024, 600
ROTATIONS = (0, 90, 180, 270)


def convert(raw, rotate):
    if len(raw) != WIDTH * HEIGHT * 4:
        sys.exit(f'fb-png: {len(raw)} bytes, a {WIDTH}x{HEIGHT}x4 dump has {WIDTH * HEIGHT * 4}')
    img = Image.frombuffer('RGBA', (WIDTH, HEIGHT), raw, 'raw', 'RGBA', 0, 1).convert('RGB')
    # PIL turns counterclockwise
    return img.rotate(-rotate, expand=True) if rotate else img


def stats(img):
    px = list(img.getdata())
    black = sum(1 for p in px if p == (0, 0, 0))
    mean = tuple(sum(p[c] for p in px) // len(px) for c in range(3))
    return black / len(px), mean


def main(argv):
    rotate = 0
    if len(argv) == 4 and argv[2] == '--rotate':
        try:
            rotate = int(argv[3])
        except ValueError:
            rotate = -1
        if rotate not in ROTATIONS:
            sys.exit(f'fb-png: --rotate takes 0, 90, 180 or 270, not {argv[3]}')
    elif len(argv) != 2:
        sys.exit(__doc__)
    img = convert(open(argv[0], 'rb').read(), rotate)
    img.save(argv[1])
    black, mean = stats(img)
    print(f'{argv[1]}: {img.width}x{img.height}, {black:.1%} black, mean RGB {mean}')


if __name__ == '__main__':
    main(sys.argv[1:])
