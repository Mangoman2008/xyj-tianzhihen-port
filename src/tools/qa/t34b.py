#!/usr/bin/env python3
"""T3c 北边界(map24) + T4a 切图 map8→10"""
import json
import os
import time

import lib


def clear_talk():
    """把可能开着的对话框翻到底"""
    for _ in range(10):
        lib.press(2050)
        time.sleep(0.35)


def north_edge():
    lib.start_game(24, 40, 8)
    lib.geometry()
    m = lib.mark()
    seq = []
    for i in range(6):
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
    p, _ = lib.shot("t3c_north")
    return {"seq": seq, "shot": p, "reached": bool(seq and seq[-1][1] <= 8.5),
            "logs": lib.greps(r"walk to|walk blocked|trigger", lib.since(m))[-6:]}


def m8_to_10():
    lib.start_game(8, 77, 18)
    lib.geometry()
    m = lib.mark()
    lib.tap(1255, 300)
    time.sleep(2.0)
    seq = []
    for i in range(4):
        lib.tap(1255, 300)
        time.sleep(2.4)
        lp = lib.last_pos(lib.since(m))
        seq.append([lp[1]["px"], lp[1]["py"]] if lp else None)
        if lib.greps(r"-> map 10", lib.since(m)):
            break
    p, _ = lib.shot("t4a_m10")
    trig = lib.greps(r"trigger|chunk map=|map loaded|blocked exit|walk blocked", lib.since(m))
    return {"ok": any("-> map 10" in t for t in trig), "logs": trig, "seq": seq, "shot": p}


if __name__ == "__main__":
    lib.start_stream()
    out = {}
    out["north"] = north_edge()
    print("T3c north", out["north"]["reached"], out["north"]["seq"], out["north"]["logs"], flush=True)
    out["m8_10"] = m8_to_10()
    print("T4a m8->10", out["m8_10"]["ok"], out["m8_10"]["seq"], flush=True)
    print("\n".join(out["m8_10"]["logs"]), flush=True)
    json.dump(out, open(os.path.join(lib.HERE, "t34b.json"), "w"), ensure_ascii=False, indent=1)
