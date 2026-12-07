#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""用系统的 CJK 字体生成 OpenSWD3e 需要的 asset/font.bin（MWD3FONT v1）。

原版字体是 MingLiU（細明體，带 EBLC/EBDT 内嵌点阵），本机没有该字体；
A3 自带的 scripts/make_font_library.py 强依赖 EBLC，遇到 Noto/FZ 字体会 KeyError。
这里用 PIL 把轮廓栅格化成 1 位点阵，格式与 GlyphLibrary::Load 完全一致：
  "SWD3FONT" + u32 version(1) + u32 strikeCount
  每个 strike: u32 size, u32 glyphCount, 然后每字形: u16 code(b1 在低字节) + size 行 × ceil(size/8) 字节（MSB 在左）
code 规则：可打印 ASCII 0x20..0x7E + Big5(ETen) 双字节，Big5 code 值 = b1 | (b2<<8)，按升序。

用法: python3 tools/gen_font_bin.py <字体文件> <输出 font.bin> [ttc face index]
"""
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

SIZES = (11, 12, 13, 15, 16, 20)


def big5_codes():
    codes = []
    for b1 in range(0xA1, 0xFA):
        for b2 in list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF)):
            raw = bytes([b1, b2])
            ch = None
            for enc in ("cp950", "big5"):
                try:
                    ch = raw.decode(enc)
                    break
                except Exception:
                    continue
            if ch is None or len(ch) != 1:
                continue
            codes.append((b1 | (b2 << 8), ch))
    return codes


def ascii_codes():
    return [(b, chr(b)) for b in range(0x20, 0x7F)]


def render_cell(font, ch, size):
    """把字符画进 size×size 单元，返回 MSB 在左的 1 位点阵行。"""
    img = Image.new("L", (size, size), 0)
    draw = ImageDraw.Draw(img)
    try:
        draw.text((size // 2, size // 2), ch, fill=255, font=font, anchor="mm")
    except Exception:
        return None
    px = img.load()
    stride = (size + 7) // 8
    rows = []
    ink = 0
    for y in range(size):
        row = bytearray(stride)
        for x in range(size):
            if px[x, y] > 100:
                row[x >> 3] |= 0x80 >> (x & 7)
                ink += 1
        rows.append(bytes(row))
    if ink == 0:
        return None
    return b"".join(rows)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    font_path, out_path = sys.argv[1], sys.argv[2]
    index = int(sys.argv[3]) if len(sys.argv) > 3 else 0

    codes = ascii_codes() + big5_codes()
    codes.sort(key=lambda kv: kv[0])

    strikes = []
    for size in SIZES:
        font = ImageFont.truetype(font_path, size, index=index)
        glyphs = []
        for code, ch in codes:
            cell = render_cell(font, ch, size)
            if cell is not None:
                glyphs.append((code, cell))
        strikes.append((size, glyphs))
        print("size %2d: %d glyphs" % (size, len(glyphs)))

    with open(out_path, "wb") as f:
        f.write(b"SWD3FONT")
        f.write(struct.pack("<I", 1))
        f.write(struct.pack("<I", len(strikes)))
        for size, glyphs in strikes:
            f.write(struct.pack("<I", size))
            f.write(struct.pack("<I", len(glyphs)))
            for code, cell in glyphs:
                f.write(struct.pack("<H", code))
                f.write(cell)
    print("wrote", out_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
