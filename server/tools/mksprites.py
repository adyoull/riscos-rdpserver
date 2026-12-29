#!/usr/bin/env python3
"""RDPServer: the sprite files from the artwork, by Strada's mksprites.py
(riscos-webkit), with RDPServer's names.

  mksprites.py OUT_DIR [ICON_DIR]
      writes OUT_DIR/!Sprites,ff9 and OUT_DIR/!Sprites11,ff9 from
      ICON_DIR (app/icons) artwork.png (a monitor showing two windows) and
      artwork-on.png (the same with a green arrow: while a client is
      connected)

Each holds !rdpserver (the application's icon), sm!rdpserver (its small
icon) and rdpserver-on (the icon bar's while a client is connected), as 32
bits a pixel (&00BBGGRR words) with an 8-bit alpha mask (bit 31 of the
mode word; RISC OS 5.2x and Select's SpriteExtend), so that the outline
blends into whatever is behind it: !Sprites 40 and 20 pixels wide at 90
dpi, !Sprites11 80 and 40 at 180 dpi. A sprite is as big as the artwork
itself, with no empty rows or columns round it; both pictures are cropped
alike, so the icon doesn't move when it changes. Needs Pillow.

Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE)."""
import os, struct, sys
from PIL import Image

OUT = sys.argv[1] if len(sys.argv) > 1 else '.'
ICONS = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'app', 'icons')

def load(name):
    return Image.open(os.path.join(ICONS, name)).convert('RGBA')

IDLE, ON = load('artwork.png'), load('artwork-on.png')

def bbox(im):
    return im.getchannel('A').point(lambda v: 255 if v > 16 else 0).getbbox()

# the same crop for both: the box round either's artwork
a, b = bbox(IDLE), bbox(ON)
BOX = (min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3]))
IDLE, ON = IDLE.crop(BOX), ON.crop(BOX)

def sprite(name, artwork, width, mode):
    height = round(artwork.height * width / artwork.width)
    # premultiplied, so that the outline keeps its own colour at the edges
    im = artwork.convert('RGBa').resize((width, height), Image.LANCZOS).convert('RGBA')
    words = width  # 32 bits a pixel: a word each
    mask_bytes = (width + 3) & ~3  # 8 bits a pixel, each row a whole number of words
    image = bytearray()
    mask = bytearray()
    for y in range(height):
        row = bytearray(mask_bytes)
        for x in range(width):
            r, g, b, a = im.getpixel((x, y))
            if not a:
                r = g = b = 0
            row[x] = a
            image += struct.pack('<I', r | g << 8 | b << 16)
        mask += row
    header_size = 44
    total = header_size + len(image) + len(mask)
    header = struct.pack('<I12s7I', total, name.encode().ljust(12, b'\0'),
                         words - 1, height - 1, 0, 31,
                         header_size, header_size + len(image), mode | 1 << 31)
    return header + bytes(image) + bytes(mask)

def area(sprites):
    body = b''.join(sprites)
    # The file is a sprite area without its first word (the area's size)
    return struct.pack('<3I', len(sprites), 16, 16 + len(body)) + body

for leaf, big, mode in (('!Sprites,ff9', 40, 0x301680B5), ('!Sprites11,ff9', 80, 0x302D0169)):
    with open(os.path.join(OUT, leaf), 'wb') as f:
        f.write(area([sprite('!rdpserver', IDLE, big, mode),
                      sprite('sm!rdpserver', IDLE, big // 2, mode),
                      sprite('rdpserver-on', ON, big, mode)]))
