#!/usr/bin/env python3
"""战斗深测：每个命令都在「1 只敌人」的新战斗里测，避免一回合被打死"""
import json
import os
import re
import sys
import time

import lib

K = {"W": 2039, "A": 2017, "S": 2035, "D": 2020, "SPACE": 2050,
     "ENTER": 2054, "ESC": 2070, "B": 2018, "T": 2077, "N": 2033, "UP": 2019, "DOWN": 2036}
HERE = lib.HERE
OUT = {}


def key(name, n=1, gap=0.45):
    for _ in range(n):
        lib.press(K[name])
        time.sleep(gap)


def blog(m):
    return [msg for _, msg in lib.since(m) if "battle:" in msg]


def last_enemy_count():
    txt = open(lib.LIVE, errors="replace").read()
    hits = re.findall(r"battle: start enemies=(\d+)", txt)
    return int(hits[-1]) if hits else -1


def on_map():
    """靠 mapscene 的 pos= 心跳判断是否回到地图"""
    return any("pos=(" in msg for _, msg in lib.since(lib.mark() - 4000))


def start_and_battle(desired=1, tries=8):
    """进一张安全的图，按 B，直到出现 desired 只敌人"""
    lib.start_game(16, 45, 29)
    lib.geometry()
    lib.tap_ok(640, 360)
    for i in range(tries):
        lib.press(K["B"])
        time.sleep(1.3)
        n = last_enemy_count()
        if n == desired:
            return n, i + 1
        # 不是想要的只数：打一下让敌人出手把自己/把他们打残，再退出
        lib.press(K["ENTER"])        # 攻击
        time.sleep(0.35)
        lib.press(K["ENTER"])        # 确认目标
        time.sleep(3.2)              # 动作 + 敌人回合
        for _ in range(4):           # BT_RESULT/OVER 里按 Enter 回地图
            lib.press(K["ENTER"])
            time.sleep(1.2)
        time.sleep(0.5)
        lib.tap_ok(640, 360)
    return -1, tries


def do_cmd(idx, name, want_target=False):
    m = lib.mark()
    key("S", idx, gap=0.3)
    lib.press(K["ENTER"])
    time.sleep(0.8)
    tgt = lib.shot("b_%s_target" % name)[0] if want_target else None
    if want_target:
        lib.press(K["ENTER"])
    time.sleep(1.5)
    p = lib.shot("b_%s" % name)[0]
    return {"idx": idx, "logs": blog(m), "shot": p, "target_shot": tgt}


def main():
    lib.start_stream()
    out = {}

    # 1) 攻击
    n, tries = start_and_battle(1)
    out["prep_attack"] = {"enemies": n, "tries": tries}
    out["attack"] = do_cmd(0, "attack", want_target=True)
    out["attack"]["enemy_count"] = n
    print("attack", out["attack"]["logs"], flush=True)
    # 记录 HP 条变化由截图体现；继续打完这场看胜利
    m = lib.mark()
    for _ in range(12):
        st = [x for x in blog(m) if "战斗胜利" in x or "你被打倒" in x]
        if st:
            break
        lib.press(K["ENTER"])     # 攻击
        time.sleep(0.3)
        lib.press(K["ENTER"])     # 目标
        time.sleep(2.6)
    out["victory_wait"] = {"logs": blog(m)[-6:], "shot": lib.shot("b_victory_panel")[0]}
    print("victory?", out["victory_wait"]["logs"], flush=True)
    time.sleep(2.0)
    lib.press(K["ENTER"])         # 关结算
    time.sleep(1.2)
    out["after_victory"] = {"logs": blog(m)[-4:], "shot": lib.shot("b_after_victory")[0]}
    print("after victory", out["after_victory"]["logs"], flush=True)

    # 2) 奇术 / 3) 物品(满) / 4) 防御 / 5) 逃跑 各起一场
    for idx, name, want in ((1, "magic", False), (2, "item_full", False),
                            (3, "defend", False), (4, "flee", False)):
        n, tries = start_and_battle(1)
        r = do_cmd(idx, name, want_target=want)
        r["enemy_count"] = n
        r["prep_tries"] = tries
        out[name] = r
        print(name, r["logs"], flush=True)

    json.dump(out, open(os.path.join(HERE, "battle_deep.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
