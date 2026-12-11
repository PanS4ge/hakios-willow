#!/usr/bin/env python3
"""Make xnuloader/ui_font.h: smooth (anti-aliased) glyphs for the loader's screens.

DejaVu Sans (Bitstream Vera / DejaVu licence: free to embed), as matplotlib ships it, at the sizes
ui.h uses. Each glyph is its box of 4-bit coverage, two pixels a byte, rows packed; the characters
are ASCII 32..126 and the Polish letters (and a few signs), found by code point (ui_glyph_index).

  python tools/make_ui_font.py
"""
import os

import matplotlib
from PIL import ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'xnuloader', 'ui_font.h')
FONTS = os.path.join(os.path.dirname(matplotlib.__file__), 'mpl-data', 'fonts', 'ttf')

EXTRA = [0x104, 0x105, 0x106, 0x107, 0x118, 0x119, 0x141, 0x142, 0x143, 0x144, 0xD3, 0xF3, 0x15A, 0x15B,
         0x179, 0x17A, 0x17B, 0x17C, 0xB7, 0x2013, 0x2026, 0x2212, 0x203A]       # Polish, middle dot, dash, ..., minus, >
CODES = list(range(32, 127)) + EXTRA

# name, file, pixel size
SIZES = [
    ('UI_FONT_TITLE', 'DejaVuSans-Bold.ttf', 64),
    ('UI_FONT_ROW', 'DejaVuSans-Bold.ttf', 42),
    ('UI_FONT_TEXT', 'DejaVuSans.ttf', 32),
    ('UI_FONT_SMALL', 'DejaVuSans.ttf', 27),
]


def build(name, file, px):
    font = ImageFont.truetype(os.path.join(FONTS, file), px)
    ascent, descent = font.getmetrics()
    glyphs, data = [], bytearray()
    for cp in CODES:
        ch = chr(cp)
        adv = round(font.getlength(ch))
        box = font.getbbox(ch, anchor='ls')       # relative to the left end of the baseline
        if box[2] <= box[0] or box[3] <= box[1]:
            glyphs.append((0, 0, 0, 0, adv, len(data)))
            continue
        mask = font.getmask(ch, anchor='ls')
        w, h = mask.size
        off = len(data)
        for y in range(h):
            row = [mask.getpixel((x, y)) for x in range(w)]
            if w % 2:
                row.append(0)
            for x in range(0, len(row), 2):
                data.append((row[x] >> 4) << 4 | (row[x + 1] >> 4))
        glyphs.append((box[0], box[1], w, h, adv, off))
    return ascent, descent, glyphs, data


def main():
    out = ['/* Made by tools/make_ui_font.py from DejaVu Sans; do not edit. */',
           '#ifndef UI_FONT_H', '#define UI_FONT_H', '#include <stdint.h>', '',
           'struct ui_glyph { int8_t x, y; uint8_t w, h, advance; uint32_t offset; };',
           'struct ui_font { int ascent, descent; const struct ui_glyph *glyph; const uint8_t *data; };', '',
           '#define UI_FONT_GLYPHS %d' % len(CODES),
           'static const uint16_t ui_font_codes[UI_FONT_GLYPHS] = {']
    for i in range(0, len(CODES), 16):
        out.append('\t' + ', '.join('0x%x' % c for c in CODES[i:i + 16]) + ',')
    out.append('};')
    total = 0
    for name, file, px in SIZES:
        ascent, descent, glyphs, data = build(name, file, px)
        total += len(data)
        low = name.lower()
        out.append('static const struct ui_glyph %s_glyph[UI_FONT_GLYPHS] = {' % low)
        for g in glyphs:
            out.append('\t{ %d, %d, %d, %d, %d, %d },' % g)
        out.append('};')
        out.append('static const uint8_t %s_data[%d] = {' % (low, max(len(data), 1)))
        for i in range(0, len(data), 32):
            out.append('\t' + ','.join(str(b) for b in data[i:i + 32]) + ',')
        out.append('};')
        out.append('static const struct ui_font %s = { %d, %d, %s_glyph, %s_data };' % (name, ascent, descent, low, low))
        out.append('')
    out.append('#endif')
    open(OUT, 'w', newline='\n').write('\n'.join(out) + '\n')
    print('%s: %d glyphs in %d sizes, %d bytes of coverage' % (os.path.normpath(OUT), len(CODES), len(SIZES), total))


if __name__ == '__main__':
    main()
