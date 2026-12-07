#!/usr/bin/env python3
"""验证繁/简双轨：字体超集、默认繁体、菜单内 T 切换、对话文本跟着变。"""
import json
import time

import lib

lib.start_stream()
lib.start_game(16, 49, 20, settle=9.0)   # map16 月河村，role 4001 在 (49,18)，距 2 格
time.sleep(1.0)
lib.sh("aa start -b com.example.xyj_all -a EntryAbility")
time.sleep(2.0)
lib.geometry()
lib.tap(640, 360)
time.sleep(0.8)
m = lib.mark()

# 1) 默认繁体：空格开对话
lib.press(2050)
time.sleep(1.5)
p_trad = lib.shot("z1_talk_trad")

# 2) 开菜单 → 按 T 切简体
lib.press(2054)
time.sleep(0.8)
p_menu_trad = lib.shot("z2_menu_trad")
lib.press(2036)          # T
time.sleep(0.8)
p_menu_hans = lib.shot("z3_menu_hans")
lib.press(2070)          # Esc 关菜单
time.sleep(0.8)
p_after = lib.shot("z4_after_toggle")

# 3) 再开一次对话看简体
lib.press(2050)
time.sleep(1.2)
lib.press(2050)
time.sleep(1.2)
p_talk_hans = lib.shot("z5_talk_hans")

print("=== 日志（字体/文本模式/对话）===")
for ts, msg in lib.since(m):
    if any(k in msg for k in ("chinese font", "[font]", "text mode", "talk role=", "menu ")):
        print(ts, msg)

print("=== shots ===")
for p in (p_trad, p_menu_trad, p_menu_hans, p_after, p_talk_hans):
    print(" ", p)
