#!/usr/bin/env python3
"""补测：物品回复（HP 不满）+ 战后回归（走路/对话）"""
import json
import os
import time

import lib

K = {"W": 2039, "A": 2017, "S": 2035, "D": 2020, "SPACE": 2050,
     "ENTER": 2054, "ESC": 2070, "B": 2018, "T": 2077}
HERE = lib.HERE


def key(name, n=1, gap=0.45):
    for _ in range(n):
        lib.press(K[name])
        time.sleep(gap)


def blog(m):
    return [msg for _, msg in lib.since(m) if "battle:" in msg]


def main():
    lib.start_stream()
    lib.start_game(16, 45, 29)
    lib.geometry()
    out = {}
    # 进战斗 → 先挨一下 → 再用物品
    lib.tap_ok(640, 360)
    lib.press(K["B"])
    time.sleep(1.4)
    m = lib.mark()
    lib.press(K["ENTER"])          # 攻击
    time.sleep(0.35)
    lib.press(K["ENTER"])          # 目标
    time.sleep(2.6)
    out["wounded"] = blog(m)
    m2 = lib.mark()
    key("S", 2, gap=0.3)           # 物品
    lib.press(K["ENTER"])
    time.sleep(1.6)
    out["item"] = blog(m2)
    out["item_shot"] = lib.shot("b_item_heal")[0]
    print("wounded", out["wounded"][-2:], flush=True)
    print("item", out["item"], flush=True)

    # 退出战斗
    for _ in range(6):
        lib.press(K["ENTER"])
        time.sleep(1.2)
        if any("pos=(" in msg for _, msg in lib.since(lib.mark() - 4000)):
            break
    lib.geometry()
    # 战后：走路
    m3 = lib.mark()
    lib.tap_ok(640, 240)
    time.sleep(2.6)
    out["walk"] = [msg for _, msg in lib.since(m3) if "walk to" in msg or "pos=(" in msg][-3:]
    # 战后：对话（走回 NPC 旁）
    lib.start_game(16, 49, 20)
    lib.geometry()
    m4 = lib.mark()
    lib.tap_ok(640, 360)
    time.sleep(0.4)
    lib.press(K["SPACE"])
    time.sleep(1.3)
    out["talk"] = [msg for _, msg in lib.since(m4) if "talk" in msg][-2:]
    out["talk_shot"] = lib.shot("b_after_talk")[0]
    print("walk", out["walk"], flush=True)
    print("talk", out["talk"], flush=True)
    json.dump(out, open(os.path.join(HERE, "battle_extra.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
