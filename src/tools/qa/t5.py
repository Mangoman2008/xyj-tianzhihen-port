#!/usr/bin/env python3
"""T5 最终取证：空格触发对话 + 翻页 + 中文文本裁剪"""
import json
import os
import subprocess
import time

from PIL import Image

import lib


def text_crop(shot, name):
    g = lib.geo()
    x0, y0 = lib.l2s(48, 540)
    x1, y1 = lib.l2s(1240, 660)
    p = os.path.join(lib.SHOTS, name + ".png")
    lib.crop(shot, (x0, y0, x1, y1), p)
    return p


def ocr(path, question):
    r = subprocess.run(["vision-read", path, "-p", question],
                       capture_output=True, text=True, timeout=180)
    return (r.stdout or "").strip()


def main():
    lib.start_stream()
    lib.start_game(16, 49, 20)
    lib.geometry()
    m = lib.mark()
    lib.press(2050)
    time.sleep(1.4)
    lines = lib.since(m)
    talks = lib.greps(r"talk", lines)
    p1, _ = lib.shot("t5_p1")
    lib.press(2050)
    time.sleep(0.9)
    p2, _ = lib.shot("t5_p2")
    lib.press(2050)
    time.sleep(0.9)
    p3, _ = lib.shot("t5_p3")
    c1 = text_crop(p1, "t5_p1_text")
    c2 = text_crop(p2, "t5_p2_text")
    c3 = text_crop(p3, "t5_p3_text")
    out = {"talks": talks, "shots": [p1, p2, p3], "crops": [c1, c2, c3],
           "dialog_open_after_3": lib.dialog_open(p3)}
    print("talks:", talks, flush=True)
    out["ocr"] = [ocr(c1, "逐字读出图中的中文，只输出原文"),
                  ocr(c2, "逐字读出图中的中文，只输出原文"),
                  ocr(c3, "逐字读出图中的中文，只输出原文")]
    print("ocr:", out["ocr"], flush=True)
    json.dump(out, open(os.path.join(lib.HERE, "t5.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
