#!/usr/bin/env python3
"""验证：Esc 关菜单不再把玩家踢回启动页；同时看中文菜单是否正常。"""
import time
import lib

lib.start_stream()
lib.start_game(16, 45, 29, settle=9.0)
m = lib.mark()
time.sleep(1.0)

# 必须先把窗口置前并点角色自己聚焦，否则应用失焦不刷新、按键进不了 SDL
lib.sh("aa start -b com.example.xyj_all -a EntryAbility")
time.sleep(2.0)
lib.geometry()
g = lib.geo()
lib.tap(640, 360)
time.sleep(0.8)

p0 = lib.shot("v1_in_game")

# 回车开菜单
lib.press(2054)
time.sleep(1.2)
p1 = lib.shot("v2_menu_open")

# Esc 关菜单
lib.press(2070)
time.sleep(1.8)
p2 = lib.shot("v3_after_esc")

# 关键判断：Esc 之后还能不能看到「开始游戏」按钮（能 = 被踢回启动页）
back_to_home = lib.find_start_button(p2) is not None

print("=== 日志 ===")
for ts, msg in lib.since(m):
    if any(k in msg for k in ("menu", "back (esc)", "map loaded", "chunk map=", "ready map=")):
        print(ts, msg)

print("=== 结果 ===")
print("Esc 后回到启动页 :", back_to_home, "(期望 False)")
print("shots:", p0, p1, p2)
