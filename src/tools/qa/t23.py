#!/usr/bin/env python3
"""T2 碰撞 + T3 边界：点按撞阻挡格 / 键盘长按撞地图四边"""
import json
import os
import time

import lib

MAPW, MAPH = 1280.0, 960.0
S_CODE, W_CODE, A_CODE, D_CODE = 2035, 2039, 2017, 2020


def pos_now(m):
    lp = lib.last_pos(lib.since(m))
    return lp[1] if lp else None


def hold_key(code, secs):
    lib.sh("uinput -K -d %d" % code)
    time.sleep(secs)
    lib.sh("uinput -K -u %d" % code)
    time.sleep(0.6)


def main():
    lib.start_stream()
    lib.raise_window()
    lib.geometry()
    out = {"probe": [], "boundary": []}

    # ---- T2: 远点点按，撞东西 ----
    probes = [("S", 640, 700), ("W", 6, 360), ("E", 1274, 360),
              ("SE", 1274, 700), ("SW", 6, 700), ("N", 640, 8)]
    for name, lx, ly in probes:
        m = lib.mark()
        before = pos_now(m)
        lib.tap(lx, ly)
        time.sleep(3.4)
        lines = lib.since(m)
        blocked = lib.greps(r"walk blocked", lines)
        after = lib.last_pos(lines)
        p, _ = lib.shot("t2_" + name)
        rec = {"dir": name, "before": before, "after": after[1] if after else None,
               "blocked": blocked, "shot": p}
        out["probe"].append(rec)
        print("T2", name, "blocked=", bool(blocked), "pos", after[1] if after else None,
              blocked[:1], flush=True)
        if blocked:
            break

    # ---- T3: 长按南/西/北，看 pos 是否被钳住 ----
    for label, code, axis, limit in (("south", S_CODE, "py", MAPH - 4),
                                     ("west", A_CODE, "px", 12.0),
                                     ("north", W_CODE, "py", 8.0),
                                     ("east", D_CODE, "px", MAPW - 12)):
        m = lib.mark()
        seq = []
        for i in range(5):
            hold_key(code, 3.0)
            time.sleep(2.2)
            lines = lib.since(m)
            lp = lib.last_pos(lines)
            if not lp:
                continue
            seq.append([lp[1]["px"], lp[1]["py"], lp[1]["dir"]])
            cur = lp[1]["px"] if axis == "px" else lp[1]["py"]
            if abs(cur - limit) <= 8:
                break
            if len(seq) >= 3 and seq[-1][0:2] == seq[-2][0:2]:
                break
        p, _ = lib.shot("t3_" + label)
        rec = {"dir": label, "axis": axis, "limit": limit, "seq": seq, "shot": p,
               "reached": bool(seq and abs(seq[-1][0 if axis == "px" else 1] - limit) <= 8)}
        out["boundary"].append(rec)
        print("T3", label, "seq", seq, "reached", rec["reached"], flush=True)

    json.dump(out, open(os.path.join(lib.HERE, "t23.json"), "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
