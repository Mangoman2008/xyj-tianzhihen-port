#!/usr/bin/env python3
"""T3d 北边界(map16 gx20) + T6 稳定性"""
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
    return round(sum(i * v for i, v in enumerate(h)) / max(1, tot), 1)


def nw_errors():
    txt = open(lib.LIVE, "r", errors="replace").read() if os.path.exists(lib.LIVE) else ""
    hits = [ln for ln in txt.splitlines() if "NativeWindowRequestBuffer" in ln]
    return len(hits), hits[:5]


def t3d():
    lib.start_game(16, 20, 12)
    lib.geometry()
    m = lib.mark()
    seq = []
    for i in range(5):
        lib.tap(640, 6)
        time.sleep(2.8)
        lp = lib.last_pos(lib.since(m))
        if not lp:
            continue
        seq.append([lp[1]["px"], lp[1]["py"], lp[1]["dir"]])
        if lp[1]["py"] <= 8.5:
            break
        if len(seq) >= 2 and seq[-1][0:2] == seq[-2][0:2]:
            break
    p, _ = lib.shot("t3d_north16")
    return {"seq": seq, "shot": p, "reached": bool(seq and seq[-1][1] <= 8.5),
            "logs": lib.greps(r"walk to|walk blocked|trigger|blocked exit", lib.since(m))[-6:]}


def main():
    lib.start_stream()
    out = {}
    out["north16"] = t3d()
    print("T3d", out["north16"]["reached"], out["north16"]["seq"], out["north16"]["logs"], flush=True)

    # 5 连切
    lib.start_game(16, 45, 29)
    lib.geometry()
    m = lib.mark()
    seq = []
    for i in range(5):
        lib.tap(1208, 35)
        time.sleep(1.8)
        lines = lib.since(m)
        seq.append({"browse": lib.greps(r"browse -> map", lines)[-1:],
                    "chunk": lib.greps(r"chunk map=", lines)[-1:],
                    "nw": lib.greps(r"NativeWindow", lines)[-1:]})
        print("switch", i + 1, seq[-1]["browse"], seq[-1]["chunk"], flush=True)
    p5, _ = lib.shot("t6_after5")
    out["switches"] = seq
    out["after5"] = {"shot": p5, "brightness": brightness(p5)}

    m = lib.mark()
    lib.press(2054)
    time.sleep(1.0)
    pm, _ = lib.shot("t6_menu_open")
    lib.press(2070)
    time.sleep(1.0)
    pc, _ = lib.shot("t6_menu_close")
    out["menu"] = {"logs": lib.greps(r"menu", lib.since(m)), "open": pm, "close": pc,
                   "open_b": brightness(pm), "close_b": brightness(pc)}
    print("menu", out["menu"]["logs"], out["menu"]["open_b"], out["menu"]["close_b"], flush=True)

    g = lib.geo()
    cx, cy = g["rect"][0] + g["rect"][2] - 46, g["rect"][1] + 36
    lib.click_screen(cx, cy)
    time.sleep(2.5)
    ps = lib.sh("ps -ef | grep xyj_all | grep -v grep | grep -v clangd")
    out["close"] = {"click": [cx, cy], "alive": "com.example.xyj_all" in ps, "ps": ps.strip()[:200]}
    p_closed, _ = lib.shot("t6_closed")
    out["close"]["shot"] = p_closed
    print("closed, alive=", out["close"]["alive"], flush=True)

    lib.start_game(None)
    p_re, _ = lib.shot("t6_reopen")
    out["reopen"] = {"shot": p_re, "brightness": brightness(p_re),
                     "logs": lib.greps(r"reloaded|map loaded|chunk map=|ready map|chinese font",
                                       lib.since(m))}
    out["nativewindow"] = nw_errors()
    print("reopen b=", out["reopen"]["brightness"], "nw=", out["nativewindow"][0], flush=True)
    json.dump(out, open(os.path.join(lib.HERE, "t36.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
