#!/usr/bin/env python3
"""生成鸿蒙应用图标：官方「天」字徽记 + 右上角 HM 角标（HarmonyOS 版标识）。

官方图标取自 swd3e.exe 的 RT_GROUP_ICON 资源（125.ico，48×48），放大到分层图标的尺寸。
输出（entry/src/main/resources/base/media/）：
  background.png 1024×1024   分层图标背景
  foreground.png 1024×1024   分层图标前景（徽记 + HM）
  startIcon.png   144×144    启动窗口图标
"""
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
# 应用图标有两份：AppScope（应用级，桌面/启动器实际取这份）和 entry（模块级，Ability 图标回退用）
MEDIA_DIRS = [
    os.path.join(ROOT, 'AppScope/resources/base/media'),
    os.path.join(ROOT, 'entry/src/main/resources/base/media'),
]
SRC_ICO = os.path.join(ROOT, 'entry/src/main/resources/rawfile/asset/launcher/125.ico')
SIZE = 1024
FONT_CANDIDATES = [
    '/system/fonts/HarmonyOS_Sans_Bold.ttf',
    '/system/fonts/HarmonyOS_Sans_SC_Bold.ttf',
    '/system/fonts/NotoSansCJK-Bold.ttc',
    '/system/fonts/NotoSerifCJK-Regular.ttc',
]


def load_font(px):
    for path in FONT_CANDIDATES:
        if os.path.exists(path):
            try:
                return ImageFont.truetype(path, px)
            except Exception:
                continue
    return ImageFont.load_default()


def emblem(px):
    """官方图标（125.ico）去掉白底后放大：先按整数倍 NEAREST 放大保留笔触，再 LANCZOS 缩到目标尺寸。"""
    from collections import deque

    im = Image.open(SRC_ICO).convert('RGBA').resize((480, 480), Image.NEAREST)
    width, height = im.size
    pixels = im.load()
    seen = [[False] * width for _ in range(height)]
    queue = deque()
    for corner in ((0, 0), (width - 1, 0), (0, height - 1), (width - 1, height - 1)):
        queue.append(corner)
        seen[corner[1]][corner[0]] = True
    while queue:
        x, y = queue.popleft()
        r, g, b, _ = pixels[x, y]
        if not (r > 235 and g > 235 and b > 235):
            continue
        pixels[x, y] = (0, 0, 0, 0)
        for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if 0 <= nx < width and 0 <= ny < height and not seen[ny][nx]:
                seen[ny][nx] = True
                queue.append((nx, ny))
    im = im.filter(ImageFilter.GaussianBlur(1.2))
    im = im.filter(ImageFilter.UnsharpMask(radius=3, percent=80, threshold=1))
    return im.resize((px, px), Image.LANCZOS)


def background():
    """暖色暗底 + 中心一点点光，衬托徽记。"""
    bg = Image.new('RGBA', (SIZE, SIZE), (26, 20, 16, 255))
    d = ImageDraw.Draw(bg)
    for y in range(SIZE):
        t = y / (SIZE - 1.0)
        r = int(38 + 26 * t)
        g = int(28 + 18 * t)
        b = int(22 + 14 * t)
        d.line([(0, y), (SIZE, y)], fill=(r, g, b, 255))
    glow = Image.new('RGBA', (SIZE, SIZE), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    gd.ellipse([SIZE * 0.12, SIZE * 0.12, SIZE * 0.88, SIZE * 0.88], fill=(196, 132, 60, 90))
    glow = glow.filter(ImageFilter.GaussianBlur(120))
    return Image.alpha_composite(bg, glow)


def hm_badge(canvas, size=210, margin=128):
    """右上角 HM 角标：深底圆角块 + 白字。"""
    chip = Image.new('RGBA', (size, int(size * 0.62)), (0, 0, 0, 0))
    d = ImageDraw.Draw(chip)
    radius = int(size * 0.20)
    d.rounded_rectangle(
        [0, 0, chip.size[0] - 1, chip.size[1] - 1],
        radius=radius,
        fill=(18, 40, 74, 235),
        outline=(92, 176, 255, 255),
        width=6,
    )
    font = load_font(int(chip.size[1] * 0.62))
    text = 'HM'
    box = d.textbbox((0, 0), text, font=font)
    d.text(
        ((chip.size[0] - (box[2] - box[0])) / 2 - box[0], (chip.size[1] - (box[3] - box[1])) / 2 - box[1]),
        text,
        font=font,
        fill=(255, 255, 255, 255),
    )
    x = SIZE - chip.size[0] - margin
    y = margin
    canvas.alpha_composite(chip, (x, y))


def foreground():
    fg = Image.new('RGBA', (SIZE, SIZE), (0, 0, 0, 0))
    e = emblem(int(SIZE * 0.66))
    fg.alpha_composite(e, ((SIZE - e.size[0]) // 2, (SIZE - e.size[1]) // 2 + 24))
    hm_badge(fg)
    return fg


def start_icon():
    im = background()
    im = Image.alpha_composite(im, foreground())
    side = min(im.size)
    im = im.crop((
        (im.size[0] - side) // 2, (im.size[1] - side) // 2,
        (im.size[0] + side) // 2, (im.size[1] + side) // 2,
    ))
    return im.resize((144, 144), Image.LANCZOS)


def main():
    bg = background()
    fg = foreground()
    start = start_icon()
    for media in MEDIA_DIRS:
        os.makedirs(media, exist_ok=True)
        bg.save(os.path.join(media, 'background.png'))
        fg.save(os.path.join(media, 'foreground.png'))
        start.save(os.path.join(media, 'startIcon.png'))
    prev = Image.alpha_composite(bg, fg).resize((512, 512), Image.LANCZOS)
    prev.convert('RGB').save(os.path.join(ROOT, 'tools/qa/shots/icon_preview.png'))
    print('written: background.png foreground.png startIcon.png + tools/qa/shots/icon_preview.png')


if __name__ == '__main__':
    main()
