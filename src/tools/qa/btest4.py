#!/usr/bin/env python3
"""战斗：逃跑成功 / 失败路径 / 5 连战 / 干扰 / 战后回归"""
import json
import os
import re
import time

import lib

K = {"W": 2039, "A": 2017, "S": 2035, "D": 2020, "SPACE": 2050,
     "ENTER": 2054, "ESC": 2070, "B": 2018, "T": 2077}
HERE = lib.HERE
OUT = {}


def key(name, n=1, gap=0.45):
    for _ in range(n):
        lib.press(K[name])
        time.sleep(gap)


def blog(m):
    return [msg for _, msg in lib.since(m) if "battle:" in msg]


def map_alive(m):
    return any("pos=(" in msg for _, msg in lib.since(m))


def on_map():
    return any("pos=(" in msg for _, msg in lib.since(lib.mark() - 4000))


def enter_battle():
    lib.geometry()
    lib.tap_ok(640, 360)
    time.sleep(0.4)
    lib.press(K["B"])
    time.sleep(1.3)


def attack_once():
    lib.press(K["ENTER"])
    time.sleep(0.3)
    lib.press(K["ENTER"])
    time.sleep(2.4)


def exit_battle():
    for _ in range(6):
        lib.press(K["ENTER"])
        time.sleep(1.3)
        if on_map():
            return True
    return False


def main():
    lib.start_stream()
    lib.start_game(16, 45, 29)
    lib.geometry()

    # ---- A. 逃跑成功 ----
    a = {"tries": 0, "logs": []}
    for i in range(6):
        enter_battle()
        m = lib.mark()
        key("S", 4, gap=0.3)
        lib.press(K["ENTER"])
        time.sleep(2.2)
        lg = blog(m)
        a["tries"] += 1
        a["logs"] += lg
        if any("成功逃离战斗" in x for x in lg):
            a["ok"] = True
            a["shot"] = lib.shot("b_flee_ok")[0]
            time.sleep(1.5)
            a["back_to_map"] = exit_battle()
            break
        # 没逃掉：等敌人回合，然后退出重来
        a["ok"] = False
        exit_battle()
    OUT["flee"] = a
    print("flee", a.get("ok"), a["tries"], a["logs"][:4], flush=True)

    # ---- B. 失败路径：一直防御 ----
    b = {"logs": []}
    enter_battle()
    m = lib.mark()
    for i in range(14):
        lg = blog(m)
        if any("你被打倒" in x for x in lg):
            break
        key("S", 3, gap=0.25)      # 防御
        lib.press(K["ENTER"])
        time.sleep(2.4)
    b["logs"] = blog(m)
    b["panel_shot"] = lib.shot("b_defeat_panel")[0]
    time.sleep(2.2)
    b["over_shot"] = lib.shot("b_defeat_over")[0]
    # 试按 Enter 看能不能回地图
    lib.press(K["ENTER"])
    time.sleep(1.5)
    b["returned_by_enter"] = on_map()
    b["after_shot"] = lib.shot("b_defeat_after")[0]
    if not b["returned_by_enter"]:
        for _ in range(3):
            lib.press(K["ENTER"])
            time.sleep(1.0)
            if on_map():
                b["returned_by_enter"] = True
                break
    OUT["defeat"] = b
    print("defeat", b["logs"][-4:], "returned", b["returned_by_enter"], flush=True)
    if not on_map():
        lib.start_game(16, 45, 29)
        lib.geometry()

    # ---- C. 5 连战 ----
    c = {"battles": [], "nw_errors": 0}
    for i in range(5):
        enter_battle()
        m = lib.mark()
        for _ in range(10):
            if any(x in mm for mm in blog(m) for x in ("战斗胜利", "你被打倒", "成功逃离")):
                break
            attack_once()
        lg = blog(m)
        won = any("战斗胜利" in x for x in lg)
        died = any("你被打倒" in x for x in lg)
        time.sleep(1.8)
        back = exit_battle()
        c["battles"].append({"i": i + 1, "won": won, "died": died, "back": back,
                             "logs": lg[-3:]})
        print("battle", i + 1, won, died, back, flush=True)
        if not back:
            lib.start_game(16, 45, 29)
            lib.geometry()
    txt = open(lib.LIVE, errors="replace").read() if os.path.exists(lib.LIVE) else ""
    c["nw_errors"] = len(re.findall(r"NativeWindowRequestBuffer", txt))
    c["shot"] = lib.shot("b_after5")[0]
    OUT["five"] = c

    # ---- D. 战斗中干扰：Enter/Esc/T ----
    enter_battle()
    m = lib.mark()
    for k in ("ENTER", "ESC", "T", "ESC", "ENTER"):
        lib.press(K[k])
        time.sleep(0.5)
    d1 = lib.shot("b_interfere")[0]
    # 干扰之后还能不能正常打完一回合
    attack_once()
    OUT["interfere"] = {"shot": d1, "logs": blog(m)[-5:],
                        "still_works": any("攻击" in x and "伤害" in x for x in blog(m))}
    print("interfere", OUT["interfere"]["logs"], flush=True)
    exit_battle()

    # ---- E. 战后回归：走路 + 对话 ----
    m = lib.mark()
    lib.tap_ok(640, 260)
    time.sleep(2.6)
    walk = [msg for _, msg in lib.since(m) if "walk to" in msg or "pos=(" in msg]
    m2 = lib.mark()
    lib.press(K["SPACE"])
    time.sleep(1.2)
    talk = [msg for _, msg in lib.since(m2) if "talk" in msg]
    OUT["regress"] = {"walk": walk[-3:], "talk": talk[-2:],
                      "shot": lib.shot("b_after_walk")[0]}
    print("regress", walk[-2:], talk[-2:], flush=True)
    json.dump(OUT, open(os.path.join(HERE, "battle_more.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
