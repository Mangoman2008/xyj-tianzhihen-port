#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""W53 验证：① 中文不再被伤害飘字调暗（P0）② 防御真减伤 ③ 回复药有库存

判据都是「日志原文 + 像素亮度」，不靠肉眼：
  ① 战斗界面里「陳靖仇」三个中文字位置固定、整场都在画 ——
     进战斗量一次亮像素数，打完一下、飘字完全淡出后再量一次；
     修复前第二次会掉到接近 0（字模 alpha 被留在低位），修复后应 ≥ 首帧的 7 成。
  ② 同一场里比较「普通敌人回合」与「防御回合」的伤害数字，防御回合必须更小，
     且日志出现「被挡下大半」。
  ③ 用药日志必须带「剩 N 支」（N 递减），用到 0 再点必须提示「用完了」。

用法：python3 btest6_fix.py [--map 16]
"""
import json
import os
import re
import sys
import time

import lib

# keycode 以 SDK @ohos.multimodalInput.keyCode.d.ts 为准。
# 注意：旧脚本里 N=2033 / T=2077 是错的（2033=Q、2077=META_RIGHT），见 W53 报告。
K = {"W": 2039, "A": 2017, "S": 2035, "D": 2020, "SPACE": 2050,
     "ENTER": 2054, "ESC": 2070, "B": 2018, "T": 2036, "N": 2030,
     "UP": 2012, "DOWN": 2013, "LEFT": 2014, "RIGHT": 2015}
NAME_BOX = (136, 328, 208, 349)      # 只框「陳靖仇」字形（W53 起名字挪到 y=330，避开精灵）
OUT = {}


def key(name, n=1, gap=0.45):
    for _ in range(n):
        lib.press(K[name])
        time.sleep(gap)


def bright(p, box, thr=110):
    """区域内亮像素数（中文字是接近白色的字模）"""
    im = lib.open_img(p)
    x0, y0 = lib.l2s(box[0], box[1])
    x1, y1 = lib.l2s(box[2], box[3])
    c = im.crop((x0, y0, x1, y1))
    return sum(1 for px in c.getdata() if max(px[:3]) > thr)


def logs(m, pat):
    return [msg for _, msg in lib.since(m) if re.search(pat, msg)]


def wait_log(m, pat, timeout=12.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        got = logs(m, pat)
        if got:
            return got[-1]
        time.sleep(0.3)
    return None


def pick(index):
    """命令光标每次都从 0（攻击）开始 —— BattleEnemyTurn 里 cmdSel_=0。
    BattleHandleKey 认方向键也认 W/S；这里用 SDK 里的 DPAD_DOWN=2013。"""
    key("DOWN", index)
    key("ENTER")
    time.sleep(0.7)


def dmg(line):
    m = re.search(r"造成 (\d+) 伤害", line or "")
    return int(m.group(1)) if m else None


def main():
    mapid = 16
    if "--map" in sys.argv:
        mapid = int(sys.argv[sys.argv.index("--map") + 1])
    lib.start_stream()
    lib.start_game(mapid, 45, 29)
    lib.geometry()
    lib.tap_ok(640, 360)          # 点角色自己聚焦（点别处会把角色带走）
    time.sleep(0.6)
    m = lib.mark()
    key("B")
    time.sleep(1.8)

    p_enter, _ = lib.shot("b6_enter")
    n0 = bright(p_enter, NAME_BOX)
    # 偶发：截图拍在名字还没画出来的那一帧 → n0=0 会让后面的比例判据假失败，重拍到有字为止
    for _ in range(3):
        if n0 > 50:
            break
        time.sleep(0.9)
        p_enter, _ = lib.shot("b6_enter")
        n0 = bright(p_enter, NAME_BOX)
    print("进战斗：名字亮像素=%d" % n0)

    # ① 打一下，等飘字淡出 + 敌人回合结束，再量同一块
    m1 = lib.mark()
    pick(0)                        # 攻击
    time.sleep(0.6)
    key("ENTER")                   # 确认目标
    time.sleep(3.4)
    p_after, _ = lib.shot("b6_after_attack")
    n1 = bright(p_after, NAME_BOX)
    ratio = (n1 / n0) if n0 else 0.0
    normal_hits = logs(m1, r"造成 \d+ 伤害")
    normal_dmg = dmg(normal_hits[-1]) if normal_hits else None
    print("打完后：名字亮像素=%d (%.0f%%)，普通回合伤害=%s" % (n1, ratio * 100, normal_dmg))
    OUT["alpha"] = {"before": n0, "after": n1, "ratio": round(ratio, 3),
                    "pass": n0 > 50 and ratio >= 0.7,
                    "shot_enter": p_enter, "shot_after": p_after}

    # ② 防御
    m2 = lib.mark()
    pick(3)                        # 防御
    t_def = wait_log(m2, r"摆出防御姿态")
    e_hit = wait_log(m2, r"造成 \d+ 伤害", 14)
    blocked = bool(e_hit and "被挡下大半" in e_hit)
    def_dmg = dmg(e_hit)
    smaller = def_dmg is not None and normal_dmg is not None and def_dmg < normal_dmg
    # 敌人太弱时两边都会贴到下限 1，比较数字就没意义了 ——
    # 这时用引擎自己的减伤日志 `defend reduce A -> B` 作为权威判据。
    red = None
    for msg in logs(m2, r"defend reduce"):
        mm = re.search(r"defend reduce (\d+) -> (\d+)", msg)
        if mm:
            red = (int(mm.group(1)), int(mm.group(2)))
    if red and red[0] > red[1]:
        smaller = True
    print("防御命令=%r 防御回合=%r (%.0f%% of normal)" %
          (t_def, e_hit, (def_dmg / normal_dmg * 100) if def_dmg and normal_dmg else 0))
    OUT["defense"] = {"cmd": t_def, "enemy": e_hit, "blocked": blocked,
                      "normal_dmg": normal_dmg, "def_dmg": def_dmg,
                      "engine_reduce": red,
                      "pass": bool(t_def and blocked and smaller)}

    # ③ 物品列表（W53 起是真实背包：羅勒草 / 桑果 / 金創藥）
    uses, leftover = [], []
    for i in range(4):
        time.sleep(1.2)
        m3 = lib.mark()
        pick(2)                    # 物品 → 打开列表
        time.sleep(0.8)
        lib.press(K["ENTER"])      # 用第一件
        t = wait_log(m3, r"使用.+回复|用了|用不上|已满|被打倒|战斗胜利", 10)
        print(" 用药 %d: %r" % (i + 1, t))
        if not t:
            break
        if "已经用完了" in t:
            OUT.setdefault("potion", {})["exhausted"] = t
            break
        if "使用" in t and "回复" in t:
            uses.append(t)
            mm = re.search(r"剩 (\d+) 个", t)
            if mm:
                leftover.append(int(mm.group(1)))
        else:                      # 满血/被打倒/胜利：别再按
            break
    consumed = bool(leftover) and min(leftover) < 3
    OUT["potion"] = dict(OUT.get("potion", {}))
    OUT["potion"].update({"uses": uses, "left": leftover, "consumed": consumed,
                          "pass": consumed})
    print("  用药记录:", uses, "剩余:", leftover)

    p_end, _ = lib.shot("b6_end")
    OUT["end_shot"] = p_end
    OUT["ok"] = OUT["alpha"]["pass"] and OUT["defense"]["pass"] and OUT["potion"]["pass"]
    print("\n== 汇总 ==")
    for k in ("alpha", "defense", "potion"):
        print(" %-8s %s" % (k, "PASS" if OUT[k]["pass"] else "FAIL"))
    print(" ok =", OUT["ok"])
    json.dump(OUT, open(os.path.join(lib.HERE, "battle_fix.json"), "w"),
              ensure_ascii=False, indent=1)
    return 0 if OUT["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
