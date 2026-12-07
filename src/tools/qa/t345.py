#!/usr/bin/env python3
"""T3b 北边界（map8）+ T4 切图 + T5 NPC 对话"""
import json
import os
import time

import lib


def boundary_north():
    lib.start_game(8, 40, 6)
    m = lib.mark()
    seq = []
    for i in range(5):
        lib.tap(640, 5)
        time.sleep(3.0)
        lp = lib.last_pos(lib.since(m))
        if not lp:
            continue
        seq.append([lp[1]["px"], lp[1]["py"], lp[1]["dir"]])
        if lp[1]["py"] <= 8.5:
            break
        if len(seq) >= 2 and seq[-1][0:2] == seq[-2][0:2]:
            break
    p, _ = lib.shot("t3b_north")
    logs = lib.greps(r"walk to|walk blocked|pos=|trigger", lib.since(m))[-8:]
    return {"seq": seq, "shot": p, "logs": logs,
            "reached": bool(seq and seq[-1][1] <= 8.5)}


def switch_test(map_id, gx, gy, taps, label, expect_to, wait=2.8):
    lib.start_game(map_id, gx, gy)
    m = lib.mark()
    p0, _ = lib.shot("t4_%s_before" % label)
    for lx, ly in taps:
        lib.tap(lx, ly)
        time.sleep(wait)
    lines = lib.since(m)
    trig = lib.greps(r"trigger|-> map|chunk map=|map loaded|save: ", lines)
    p1, _ = lib.shot("t4_%s_after" % label)
    ok = any(("-> map %d" % expect_to) in t or ("id=%d (chunk bg)" % expect_to) in t for t in trig)
    return {"label": label, "from": map_id, "expect_to": expect_to, "ok": ok,
            "logs": trig, "before": p0, "after": p1}


def npc_test():
    lib.start_game(16, 49, 20)
    m = lib.mark()
    p0, _ = lib.shot("t5_0_before")
    lib.press(2050)
    time.sleep(1.2)
    p1, _ = lib.shot("t5_1_line1")
    lib.press(2050)
    time.sleep(0.9)
    p2, _ = lib.shot("t5_2_line2")
    lib.press(2050)
    time.sleep(0.9)
    p3, _ = lib.shot("t5_3_line3")
    lib.press(2050)
    time.sleep(0.9)
    p4, _ = lib.shot("t5_4_after")
    lines = lib.since(m)
    return {"talks": lib.greps(r"talk", lines),
            "shots": [p0, p1, p2, p3, p4], "logs": lib.greps(r"talk", lines)}


if __name__ == "__main__":
    lib.start_stream()
    out = {}
    out["north"] = boundary_north()
    print("T3b north", out["north"]["reached"], out["north"]["seq"], flush=True)
    out["m8_to_10"] = switch_test(8, 76, 18, [(1274, 300)], "m8", 10)
    print("T4 m8->10", out["m8_to_10"]["ok"], out["m8_to_10"]["logs"][-4:], flush=True)
    out["m24_to_16"] = switch_test(24, 3, 20, [(20, 360)], "m24", 16)
    print("T4 m24->16", out["m24_to_16"]["ok"], out["m24_to_16"]["logs"][-4:], flush=True)
    out["npc"] = npc_test()
    print("T5", out["npc"]["talks"], flush=True)
    json.dump(out, open(os.path.join(lib.HERE, "t345.json"), "w"), ensure_ascii=False, indent=1)
