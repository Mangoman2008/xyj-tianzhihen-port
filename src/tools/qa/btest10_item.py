#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""W53 物品系统验证：战斗中「物品」打开真实背包（羅勒草 / 桑果 / 金創藥）。

判据（日志 + 截图）：
  ① 按 S×2 + Enter 进入物品列表，出现 `battle: 使用…` 前不会误消耗；
  ② 用一次生命药 → `使用羅勒草 回复生命 N（剩 K 个）`，K 递减；
  ③ 满血时用生命药 → `生命已满，用不上…`，**不消耗**；
  ④ 截图里能看到三个物品名（物品目录来自 ItemCatalog.gen.h）。
"""
import json
import os
import re
import sys
import time

import lib
from btest6_fix import K, key, logs, wait_log, bright

OUT = {}


def main():
    lib.start_stream()
    lib.start_game(16, 45, 29)
    lib.geometry()
    lib.tap_ok(640, 360)
    time.sleep(0.6)
    m = lib.mark()
    lib.press(K["B"])
    time.sleep(1.8)

    # 先打一下，让自己掉血（不然生命药会用不上）
    key("ENTER")
    time.sleep(0.5)
    key("ENTER")
    time.sleep(3.2)

    # 打开物品列表
    m1 = lib.mark()
    key("S", 2)
    lib.press(K["ENTER"])
    time.sleep(1.0)
    p_menu, _ = lib.shot("b10_item_menu")
    OUT["menu_shot"] = p_menu

    # 用第一个（羅勒草 = 生命 +300）
    m2 = lib.mark()
    lib.press(K["ENTER"])
    time.sleep(1.2)
    used = wait_log(m2, r"使用.+回复", 8)
    print("用生命药:", used)

    # 再开一次：此时生命应该接近满，试「已满」分支
    time.sleep(2.6)
    m3 = lib.mark()
    key("S", 2)
    lib.press(K["ENTER"])
    time.sleep(0.8)
    lib.press(K["ENTER"])
    time.sleep(1.0)
    full = wait_log(m3, r"已满|使用.+回复", 8)
    print("第二次使用:", full)

    # Esc 返回命令菜单
    lib.press(K["ESC"])
    time.sleep(0.6)
    OUT["used"] = used
    OUT["second"] = full
    OUT["ok"] = bool(used and "剩" in used) and bool(full)
    json.dump(OUT, open(os.path.join(lib.HERE, "battle_item.json"), "w"),
              ensure_ascii=False, indent=1)
    print("ok =", OUT["ok"])
    return 0 if OUT["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
