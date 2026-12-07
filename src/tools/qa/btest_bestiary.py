#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""圖鑑（神魔異事錄）页签回归：开菜单 → 按 6 切到第 6 页 → 翻页截图。"""
import sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lib

K = {"ENTER": 2054, "ESC": 2070, "DOWN": 2013, "UP": 2012, "6": 2006, "5": 2005}

def main():
    lib.start_game()
    m = lib.mark()
    lib.press(K["ENTER"])
    time.sleep(1.2)
    lib.press(K["6"])
    time.sleep(1.2)
    lib.shot("best1_first")
    for _ in range(30):
        lib.press(K["DOWN"], hold=0.03)
    time.sleep(1.0)
    lib.shot("best2_mid")
    for _ in range(120):
        lib.press(K["DOWN"], hold=0.03)
    time.sleep(1.0)
    lib.shot("best3_last")
    lines = lib.since(m)
    for pat in ("menu tab=", "menu open", "menu "):
        for ln in lib.greps(pat, lines)[:12]:
            print(ln)
    print("---- done")

if __name__ == "__main__":
    main()
