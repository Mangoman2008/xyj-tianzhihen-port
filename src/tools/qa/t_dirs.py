#!/usr/bin/env python3
"""八方向朝向测试：8 次点按 → 读 dir 日志 + 裁角色图拼成对照表"""
import json
import os
import sys
import time
from PIL import Image, ImageDraw

import driver

HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(HERE, "shots")
MAPW, MAPH = 1280.0, 960.0  # map16
CW, CH = 16, 16

DIRS = [
    ("N", 0, -50), ("S", 0, 50), ("E", 50, 0), ("W", -50, 0),
    ("NE", 35, -35), ("SW", -35, 35), ("NW", -35, -35), ("SE", 35, 35),
]


def map_to_logical(px, py):
    camX = min(max(px - MAPW / 4.0, 0.0), max(0.0, MAPW - MAPW / 2.0))
    camY = min(max(py - MAPH / 4.0, 0.0), max(0.0, MAPH - MAPH / 2.0))
    return (px - camX) * 2.0, (py - camY) * 2.0


def last_state():
    """从最近日志取最后的 pos / dir"""
    logs = driver.hilog(r"pos=|walk to|walk blocked")
    pos, dr, blocked = None, None, False
    for ts, msg in logs[-12:]:
        if "pos=(" in msg:
            import re
            m = re.search(r"pos=\((-?\d+),(-?\d+)\) dir=(\w+)", msg)
            if m:
                pos = (float(m.group(1)), float(m.group(2)))
                dr = m.group(3)
        elif "walk blocked" in msg:
            blocked = True
    return pos, dr, blocked, [m for _, m in logs[-6:]]


def crop_char(img_path, out_path, feet_screen, w=340, h=380):
    im = Image.open(img_path).convert("RGB")
    x, y = feet_screen
    box = (int(x - w / 2), int(y - h + 40), int(x + w / 2), int(y + 40))
    c = im.crop(box)
    c = c.resize((c.width * 2, c.height * 2), Image.LANCZOS)
    c.save(out_path)
    return out_path


def main():
    results = []
    for name, dx, dy in DIRS:
        driver.tap(640 + dx, 360 + dy)
        time.sleep(1.6)
        pos, dr, blocked, tail = last_state()
        shot, md5 = driver.shot("dir_" + name)
        if pos is None:
            pos = (784.0, 336.0)
        lx, ly = map_to_logical(pos[0], pos[1])
        feet = driver.l2s(lx, ly)
        cp = crop_char(shot, os.path.join(SHOTS, "char_" + name + ".jpg"), feet)
        results.append({"want": name, "dir_log": dr, "pos": pos,
                        "walk_blocked": blocked, "shot": shot, "crop": cp,
                        "log_tail": tail})
        print(name, "->", dr, "pos", pos, "blocked", blocked, flush=True)
    json.dump(results, open(os.path.join(HERE, "dirs8.json"), "w"),
              ensure_ascii=False, indent=1)

    # 拼图
    cols, rows = 4, 2
    tw, th = 320, 360
    sheet = Image.new("RGB", (cols * tw, rows * th), (20, 20, 20))
    d = ImageDraw.Draw(sheet)
    for i, r in enumerate(results):
        im = Image.open(r["crop"]).convert("RGB").resize((tw, th - 30))
        cx, cy = (i % cols) * tw, (i // cols) * th
        sheet.paste(im, (cx, cy + 30))
        label = "%s  log:%s%s" % (r["want"], r["dir_log"], " BLOCKED" if r["walk_blocked"] else "")
        d.text((cx + 8, cy + 8), label, fill=(255, 255, 0))
    sheet.save(os.path.join(SHOTS, "dirs8_sheet.jpg"), quality=92)
    print("sheet saved")


if __name__ == "__main__":
    main()
