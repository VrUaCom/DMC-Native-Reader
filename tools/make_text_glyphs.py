#!/usr/bin/env python3
"""Writes app/src/main/cpp/third_party/noto_text/text_glyphs.inl: 20 x 20
one-bit pictures of the characters the game's texts use beyond ASCII (JIS X
0208 with the Windows extensions, GB 2312, Big5 level 1, accented Latin,
Greek, Cyrillic), drawn from Noto Sans CJK (SIL Open Font License 1.1), and
the Shift-JIS table. usage: make_text_glyphs.py NotoSansCJK-Medium.ttc out.inl"""
import struct, sys, zlib
from PIL import Image, ImageDraw, ImageFont

codes = set()
def add(encoding, leads, trails):
    for lead in leads:
        for trail in trails:
            try:
                text = bytes([lead, trail]).decode(encoding)
            except UnicodeDecodeError:
                continue
            if len(text) == 1 and 0xA0 < ord(text) < 0x10000 and not 0xE000 <= ord(text) < 0xF900:
                codes.add(ord(text))
add('cp932', range(0x81, 0xFD), range(0x40, 0xFD))
add('gb2312', range(0xA1, 0xF8), range(0xA1, 0xFF))
add('big5', range(0xA1, 0xC7), range(0x40, 0xFF))
codes |= set(range(0xA1, 0x180)) | set(range(0x391, 0x3CA)) | set(range(0x400, 0x460)) | {0x490, 0x491}
codes |= set(range(0x2010, 0x2028)) | {0x20AC, 0x2122} | set(range(0xFF61, 0xFFA0))
codes = sorted(codes)

NARROW_END = 0x2000  # below it a character takes one cell
def font(size):
    return ImageFont.truetype(sys.argv[1], size, index=0, layout_engine=ImageFont.Layout.BASIC)
wide, narrow = font(20), font(16)
half = lambda c: c < NARROW_END or 0xFF61 <= c < 0xFFA0

out = bytearray(struct.pack('<H', len(codes)))
for c in codes:
    out += struct.pack('<H', c)
for c in codes:
    im = Image.new('L', (20, 20), 0)
    ImageDraw.Draw(im).text((0, 17), chr(c), fill=255, font=narrow if half(c) else wide, anchor='ls')
    bits = bytearray(50)
    for i, v in enumerate(im.tobytes()):
        if v >= 112:
            bits[i >> 3] |= 128 >> (i & 7)
    out += bits
# Shift-JIS: leads 0x81..0x9F, 0xE0..0xFC; trails 0x40..0xFC.
for lead in [*range(0x81, 0xA0), *range(0xE0, 0xFD)]:
    for trail in range(0x40, 0xFD):
        try:
            text = bytes([lead, trail]).decode('cp932')
            code = ord(text) if len(text) == 1 and not 0xE000 <= ord(text) < 0xF900 else 0
        except UnicodeDecodeError:
            code = 0
        out += struct.pack('<H', code)

packed = zlib.compress(bytes(out), 9)
padded = packed + b'\0' * (-len(packed) % 8)
with open(sys.argv[2], 'w', newline='\n') as f:
    f.write('// Written by tools/make_text_glyphs.py; do not edit. Glyphs: Noto Sans CJK\n'
            '// (c) 2014-2021 Adobe, SIL Open Font License 1.1 (OFL.txt beside this file).\n')
    f.write(f'inline constexpr std::size_t kPackedSize = {len(packed)}U;\n')
    f.write(f'inline constexpr std::size_t kUnpackedSize = {len(out)}U;\n')
    f.write('inline constexpr std::uint64_t kPacked[] = {\n')
    words = struct.unpack(f'<{len(padded) // 8}Q', padded)
    for i in range(0, len(words), 8):
        f.write(','.join(f'0x{w:X}U' for w in words[i:i + 8]) + ',\n')
    f.write('};\n')
print(len(codes), 'characters', len(packed), 'bytes packed')
