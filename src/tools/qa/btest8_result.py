#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""W53 终局验证：一直打到结算面板，确认「战斗胜利/战斗失败」等中文没被飘字调暗。

这是 P0 的原始现场：QA 的 b_panel_crop.png 里「战斗胜利/获得经验/金钱」几乎不可见。
判据：面板标题区（逻辑 520..760 × 276..316）亮像素 ≥ 首帧玩家名的 20%，且日志有结算行。
"""
import json
import os
import re
import sys
import time

import lib
from btest6_fix import K, NAME_BOX, bright, logs, wait_log

PANEL_BOX = (520, 276, 760, 316)     # 结算面板标题「戰斗勝利/你被打倒了……」


def main():
    lib.start_stream()
    lib.start_game(16, 45, 29)
    lib.geometry()
    lib.tap_ok(640, 360)
    time.sleep(0.6)
    m = lib.mark()
    lib.press(K["B"])
    time.sleep(1.8)
    p0, _ = lib.shot("b8_enter")
    base = bright(p0, NAME_BOX)

    end = None
    attacks = 0
    for i in range(14):
        lib.press(K["ENTER"])      # 攻击
        time.sleep(0.5)
        lib.press(K["ENTER"])      # 确认目标
        attacks += 1
        time.sleep(3.0)
        hits = logs(m, r"战斗胜利|你被打倒了")
        if hits:
            end = hits[-1]
            break
    print("攻击 %d 次，结局: %r" % (attacks, end))
    time.sleep(0.8)
    p1, _ = lib.shot("b8_result")
    panel = bright(p1, PANEL_BOX)
    ratio = panel / max(base, 1)
    print("面板标题亮像素=%d（占首帧名字 %.0f%%）" % (panel, ratio * 100))
    ok = bool(end) and panel >= 40 and ratio >= 0.2
    json.dump({"end": end, "attacks": attacks, "panel_bright": panel,
               "name_bright": base, "ratio": round(ratio, 3), "ok": ok,
               "shots": [p0, p1]},
              open(os.path.join(lib.HERE, "battle_result.json"), "w"),
              ensure_ascii=False, indent=1)
    print("ok =", ok)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
