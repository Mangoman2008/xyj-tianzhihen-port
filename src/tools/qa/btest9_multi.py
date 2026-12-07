#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""W53 补测：难度护栏在「3 只敌人」时是否真的把一回合总伤害压到 1/3 HP 以内。

QA 的原始事故是 3 只怪一回合 481 伤害 > 420 HP。敌人数量是随机的 1~3，
所以这里反复进战斗，直到随机到 3 只，再统计一整个敌人回合的总伤害。
判据：atk_scale < 1 且 一回合总伤害 ≤ 玩家最大 HP 的 1/3 × 1.2（留随机余量）。
"""
import json
import os
import re
import sys
import time

import lib
from btest6_fix import K, logs

MAX_TRIES = 8
HP = 420


def one_round_total(m, wait=3.2):
    """攻击一次并统计随后敌人回合的总伤害"""
    lib.press(K["ENTER"])
    time.sleep(0.5)
    lib.press(K["ENTER"])
    time.sleep(wait)
    # 只统计「敌人打玩家」：日志形如 `<怪名> 攻击/会心一击 造成 N 伤害`；
    # 玩家那两条是「攻击 <怪名>…」和「奇术命中 …」，必须排除，否则会把自己的伤害算进来。
    hits = logs(m, r"battle: ")
    out = []
    for h in hits:
        msg = h[len("battle: "):] if h.startswith("battle: ") else h
        if not re.match(r"^\S+ (攻击|会心一击)", msg):
            continue
        mm = re.search(r"造成 (\d+) 伤害", msg)
        if mm:
            out.append(int(mm.group(1)))
    return out


def main():
    lib.start_stream()
    best = None
    for attempt in range(1, MAX_TRIES + 1):
        lib.start_game(16, 45, 29)
        lib.geometry()
        lib.tap_ok(640, 360)
        time.sleep(0.5)
        m = lib.mark()
        lib.press(K["B"])
        time.sleep(1.6)
        start = logs(m, r"遭遇 \d+ 只敌人")
        n = int(re.search(r"(\d+) 只", start[-1]).group(1)) if start else 0
        scale = logs(m, r"atk_scale=")
        print("第 %d 次：敌人 %d 只，%s" % (attempt, n, scale[-1] if scale else "-"))
        if n == 3:
            dmgs = one_round_total(m)
            total = sum(dmgs)
            sm = re.search(r"atk_scale=([\d.]+)", scale[-1]) if scale else None
            sc = float(sm.group(1)) if sm else None
            budget = HP // 3
            ok = bool(sc is not None and sc < 1.0 and total <= budget * 1.2)
            best = {"enemies": n, "atk_scale": sc, "hits": dmgs, "total": total,
                    "budget": budget, "limit": int(budget * 1.2), "ok": ok,
                    "start_log": start[-1], "scale_log": scale[-1] if scale else None}
            print("  一回合伤害:", dmgs, "合计", total, "上限", int(budget * 1.2))
            break
    if best is None:
        print("8 次都没随机到 3 只敌人，改判「未覆盖」")
        best = {"ok": False, "note": "没随机到 3 敌"}
    json.dump(best, open(os.path.join(lib.HERE, "battle_multi.json"), "w"),
              ensure_ascii=False, indent=1)
    print("ok =", best["ok"])
    return 0 if best["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
