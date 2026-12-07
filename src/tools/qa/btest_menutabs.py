#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""三个「天之痕」页签回归：煉妖(4) / 符鬼(5) / 圖鑑(6)。
按键：ENTER 开菜单，数字 1..6 切页签，DOWN 翻行。"""
import sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lib

K = {"ENTER": 2054, "ESC": 2070, "DOWN": 2013, "UP": 2012,
     "1": 2001, "4": 2004, "5": 2005, "6": 2006}


def page(tab_key, name, downs=0):
    lib.press(K[str(tab_key)])
    time.sleep(0.8)
    for _ in range(downs):
        lib.press(K["DOWN"], hold=0.02)
    time.sleep(0.8)
    lib.shot(name)


def main():
    lib.start_game()
    m = lib.mark()
    lib.press(K["ENTER"])
    time.sleep(1.5)
    page(4, "t1_alchemy")
    page(5, "t2_ghost")
    page(6, "t3_bestiary")
    for _ in range(40):
        lib.press(K["DOWN"], hold=0.02)
    time.sleep(0.8)
    lib.shot("t4_bestiary_mid")
    lines = lib.since(m)
    for pat in ("ghost:", "menu tab=", "menu open"):
        for ln in lib.greps(pat, lines)[:14]:
            print(ln)
    print("---- done")


if __name__ == "__main__":
    main()
