#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""W53 补测：BOSS 战入口（N 键）—— 上一轮 QA 没测。

只验三件事：进得去 / 名字是中文且看得见 / 难度护栏系数生效。
"""
import json
import os
import re
import sys
import time

import lib
from btest6_fix import K, NAME_BOX, bright, logs, wait_log


def main():
    lib.start_stream()
    lib.start_game(16, 45, 29)
    lib.geometry()
    lib.tap_ok(640, 360)
    time.sleep(0.6)
    m = lib.mark()
    lib.press(K["N"])
    time.sleep(2.0)

    head = wait_log(m, r"强敌 .* 出现", 8)
    scale = wait_log(m, r"atk_scale=", 8)
    print("BOSS 进场:", head)
    print("护栏系数:", scale)
    p0, _ = lib.shot("b7_boss")
    n0 = bright(p0, NAME_BOX)

    # 打一下，确认中文还在
    lib.press(K["ENTER"])
    time.sleep(0.6)
    lib.press(K["ENTER"])
    time.sleep(3.4)
    p1, _ = lib.shot("b7_boss_after")
    n1 = bright(p1, NAME_BOX)
    hit = logs(m, r"造成 \d+ 伤害")
    print("打完后名字亮像素 %d -> %d" % (n0, n1))
    print("伤害日志:", hit[-2:])

    ok = bool(head) and bool(scale) and n0 > 50 and n1 / max(n0, 1) >= 0.7
    json.dump({"head": head, "scale": scale, "bright": [n0, n1],
               "hits": hit[-3:], "ok": ok},
              open(os.path.join(lib.HERE, "battle_boss.json"), "w"),
              ensure_ascii=False, indent=1)
    print("ok =", ok)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
