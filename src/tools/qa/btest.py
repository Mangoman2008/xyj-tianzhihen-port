#!/usr/bin/env python3
"""战斗系统测试：进入 / 5 个命令 / 敌人回合 / 数字显示 / 会心 / 胜负 / 连战 / 干扰 / 回归"""
import json
import os
import re
import sys
import time

import lib

K = {"W": 2039, "A": 2017, "S": 2035, "D": 2020, "SPACE": 2050,
     "ENTER": 2054, "ESC": 2070, "B": 2018, "T": 2077, "N": 2033}
OUT = {}
HERE = lib.HERE


def key(name, n=1, gap=0.45):
    for _ in range(n):
        lib.press(K[name])
        time.sleep(gap)


def logs_since(m, pat=None):
    ls = lib.since(m)
    if pat:
        return [msg for _, msg in ls if re.search(pat, msg)]
    return [msg for _, msg in ls]


def battle_state(m):
    return logs_since(m, r"battle:")


def enter_battle(mapid=16, gx=45, gy=29):
    lib.start_game(mapid, gx, gy)
    lib.geometry()
    m = lib.mark()
    ok, mm = lib.tap_ok(640, 360)          # 点角色自己聚焦（不移动）
    time.sleep(0.5)
    lib.press(K["B"])
    time.sleep(1.2)
    return m, lib.since(m)


def snap(name):
    p, h = lib.shot(name)
    return p


if __name__ == "__main__":
    lib.start_stream()
    m, ls = enter_battle()
    print("== 进战斗日志 ==")
    for ts, msg in ls:
        print(" ", ts, msg)
    p = snap("b_enter")
    OUT["enter"] = {"shot": p, "logs": [x[1] for x in ls]}
    print("shot", p)
    json.dump(OUT, open(os.path.join(HERE, "battle1.json"), "w"), ensure_ascii=False, indent=1)
