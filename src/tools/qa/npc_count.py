#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""W53 复核：NPC 数量对不上的 4 张图（8/10/12/177）。

判据：引擎日志 `npc map=N drawn=D skipped=S missing=M`。
期望：drawn = 数据条数 - skipped - missing，且 missing 只出现在 actor 指向图集缺失 seq 的记录上。
"""
import json
import os
import re
import sys
import time

import lib

MAPS = [8, 10, 12, 177]
if "--maps" in sys.argv:                      # 例：--maps 8,16,269
    MAPS = [int(x) for x in sys.argv[sys.argv.index("--maps") + 1].split(",") if x]


def data_counts():
    s = open(os.path.join(lib.HERE, '..', '..', 'engine', 'src', 'MapNpcs.gen.h'),
             encoding='utf-8').read()
    rows = [tuple(int(x) for x in m.groups()) for m in
            re.finditer(r'\{(\d+), (\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (-?\d+), (\d+)\}', s)]
    out = {}
    for r in rows:
        out.setdefault(r[0], []).append(r)
    return out


def main():
    lib.start_stream()
    data = data_counts()
    res = {}
    for mid in MAPS:
        lib.start_game(mid, 20, 20, settle=6.0)
        lib.geometry()
        ls = lib.since(lib.mark() - 6000)
        got = [m for _, m in ls if re.search(r"npc map=%d drawn=" % mid, m)]
        line = got[-1] if got else None
        m = re.search(r"drawn=(\d+) skipped=(\d+).*missing=(\d+)", line or "")
        drawn, skipped, missing = (tuple(int(x) for x in m.groups()) if m else (None,) * 3)
        want = len(data.get(mid, []))
        ok = line is not None and drawn is not None and want == drawn + skipped + missing
        res[mid] = {"want": want, "drawn": drawn, "skipped": skipped, "missing": missing,
                    "log": line, "ok": ok}
        print("map %-3d 数据 %d 条 -> drawn=%s skipped=%s missing=%s %s" %
              (mid, want, drawn, skipped, missing, "OK" if ok else "FAIL"))
        if mid in (8, 10, 12) and drawn is not None:
            p, _ = lib.shot("npc_m%d" % mid)
            res[mid]["shot"] = p
    json.dump(res, open(os.path.join(lib.HERE, "npc_count.json"), "w"), ensure_ascii=False, indent=1)
    good = all(v["ok"] for v in res.values())
    print("ok =", good)
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
