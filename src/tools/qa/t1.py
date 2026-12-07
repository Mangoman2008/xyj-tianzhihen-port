#!/usr/bin/env python3
"""T1 八方向朝向：点按 8 个方向 → 日志 dir + 角色裁剪图"""
import json
import os
import sys
import time

import lib

MAPW, MAPH = 1280.0, 960.0
DIRS = [("N", 0, -55), ("S", 0, 55), ("E", 55, 0), ("W", -55, 0),
        ("NE", 40, -40), ("SW", -40, 40), ("NW", -40, -40), ("SE", 40, 40)]


def main():
    lib.start_stream()
    lib.raise_window()
    lib.geometry()
    res = []
    for name, dx, dy in DIRS:
        m = lib.mark()
        t0 = time.time()
        lib.tap(640 + dx, 360 + dy)
        time.sleep(3.6)
        lines = lib.since(m)
        lp = lib.last_pos(lines)
        p, h = lib.shot("t1_" + name)
        pos = lp[1] if lp else {"px": 0, "py": 0, "dir": "?"}
        lx, ly = lib.map_to_logical(pos["px"], pos["py"], MAPW, MAPH)
        cp = lib.char_crop_path("t1_" + name, lx, ly)
        walks = lib.greps(r"walk to|walk blocked|talk", lines)
        res.append({"want": name, "dir": pos["dir"], "pos": [pos["px"], pos["py"]],
                    "shot": p, "crop": cp, "logs": walks, "elapsed": round(time.time() - t0, 1)})
        print(name, "->", pos["dir"], pos["px"], pos["py"], walks[-1] if walks else "", flush=True)
    json.dump(res, open(os.path.join(lib.HERE, "t1_dirs.json"), "w"), ensure_ascii=False, indent=1)
    sheet = lib.sheet([r["crop"] for r in res],
                      ["%s  log=%s" % (r["want"], r["dir"]) for r in res],
                      os.path.join(lib.SHOTS, "t1_sheet.jpg"))
    print("sheet", sheet)


if __name__ == "__main__":
    main()
