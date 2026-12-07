#!/usr/bin/env python3
"""T6 稳定性：连切 5 图 / 菜单开合 / 关窗口再开 / 黑屏与 NativeWindow 错误"""
import json
import os
import re
import time

from PIL import Image

import lib


def brightness(path):
    im = Image.open(path).convert("L")
    g = lib.geo()
    box = (g["rect"][0] + 60, g["contentTop"] + 80,
           g["rect"][0] + g["rect"][2] - 60, g["contentTop"] + g["sdl"][1] - 60)
    im = im.crop(box)
    h = im.histogram()
    tot = sum(h)
    mean = sum(i * v for i, v in enumerate(h)) / max(1, tot)
    return round(mean, 1)


def nw_errors():
    txt = open(lib.LIVE, "r", errors="replace").read() if os.path.exists(lib.LIVE) else ""
    return len(re.findall(r"NativeWindowRequestBuffer", txt)), \
        len(re.findall(r"(ERROR|error).*(NativeWindow)", txt))


def main():
    lib.start_stream()
    out = {}
    lib.start_game(16, 45, 29)
    m = lib.mark()
    seq = []
    for i in range(5):
        lib.tap(1208, 35)
        time.sleep(1.6)
        lines = lib.since(m)
        seq.append({
            "browse": lib.greps(r"browse -> map", lines)[-1:],
            "chunk": lib.greps(r"chunk map=", lines)[-1:],
            "nw": lib.greps(r"NativeWindow", lines)[-2:],
        })
        print("switch", i + 1, seq[-1], flush=True)
    p5, _ = lib.shot("t6_after5")
    out["switches"] = seq
    out["after5"] = {"shot": p5, "brightness": brightness(p5)}

    # 菜单
    m = lib.mark()
    lib.press(2054)
    time.sleep(0.8)
    pm, _ = lib.shot("t6_menu_open")
    lib.press(2070)
    time.sleep(0.8)
    pc, _ = lib.shot("t6_menu_close")
    lines = lib.since(m)
    out["menu"] = {"open_logs": lib.greps(r"menu", lines), "open": pm, "close": pc,
                   "open_brightness": brightness(pm), "close_brightness": brightness(pc)}
    print("menu", out["menu"]["open_logs"], flush=True)

    # 关窗口再开
    g = lib.geo()
    close_x = g["rect"][0] + g["rect"][2] - 46
    close_y = g["rect"][1] + 36
    m = lib.mark()
    lib.click_screen(close_x, close_y)
    time.sleep(2.5)
    ps = lib.sh("ps -ef | grep xyj_all | grep -v grep | grep -v clangd")
    out["close"] = {"click": [close_x, close_y], "alive_after_close": "com.example.xyj_all" in ps,
                    "ps": ps.strip()[:300]}
    print("close ->", out["close"]["alive_after_close"], flush=True)
    p_closed, _ = lib.shot("t6_closed")
    out["close"]["shot"] = p_closed

    # 重开
    lib.start_game(None)
    p_re, _ = lib.shot("t6_reopen")
    out["reopen"] = {"shot": p_re, "brightness": brightness(p_re),
                     "logs": lib.greps(r"reloaded|map loaded|chunk map=|ready map", lib.since(m))}
    errs = nw_errors()
    out["nativewindow"] = {"count": errs[0], "errors": errs[1]}
    print("reopen brightness", out["reopen"]["brightness"], "nw", errs, flush=True)
    json.dump(out, open(os.path.join(lib.HERE, "t6.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
