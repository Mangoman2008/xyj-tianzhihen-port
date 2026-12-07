#!/usr/bin/env python3
"""A3（OpenSWD3e）鸿蒙版自动试玩：一条命令从冷启动跑到第一段剧情，全程无人工点击。

用法（在 tools/qa 下）：
    python3 a3play.py                # 冷启动 → 开始游戏 → 开场 → 标题「起」→ 名字确认 → 进图 → 截图
    python3 a3play.py --keep         # 不冷启动，从当前画面接着跑
    python3 a3play.py --shot name    # 只截一张 shots/name.jpg
    python3 a3play.py --talk         # 进图后连点对话推进 6 次，每次都截图

坐标换算：窗口矩形来自 hidumper，画面尺寸来自 A3 日志 sdlwin=WxH，
640x480 逻辑画面按 min(scaleX, scaleY) letterbox 居中；每次点击都重新测量。
"""
import argparse
import time

import lib
import a3geo

# 640x480 逻辑坐标（原版界面元素位置，来自 A3 源码常量）
TITLE_START = (153, 350)     # 标题「起」
NAME_CONFIRM = (407, 318)    # 名字框「Ent 確定」按钮（Menu::Confirm*）
LAUNCHER_START = (239, 379)  # 启动器「開始遊戲」（Launcher::Layout，0x70x0x28）

APP = 'com.example.xyj_all'


def focus():
    """把游戏窗口拉到最前：窗口在后面时注入的点击会打到别的程序上（踩过：点进浏览器充值页）。"""
    lib.require_focus()


def log_tail(mark, pats=('click win=', 'launcher', 'map view', 'movie', 'TalkEnd')):
    for ts, msg in lib.since(mark):
        if any(p in msg for p in pats):
            print('   ', ts, msg)


def start_app(settle=9.0):
    """冷启动：force-stop 后拉起，并点掉 ArkUI 启动页的「开始游戏」（金色按钮）。"""
    lib.start_stream()
    lib.sh('aa force-stop %s' % APP)
    time.sleep(1.5)
    lib.sh('aa start -b %s -a EntryAbility' % APP)
    time.sleep(settle)
    p = lib.snap_raw('_boot')
    button = lib.find_start_button(p)
    if button is not None:
        print('ArkUI 启动页：点「开始游戏」', button)
        lib.click_screen(*button)
        time.sleep(9.0)
    else:
        # 已经停在 A3 自己的启动器（没有 ArkUI 那排金色按钮）
        print('没有 ArkUI 启动页，按 A3 启动器处理')


def to_map(skip_movie=6):
    """A3 启动器 → 开场影片（点掉）→ 标题「起」→ 名字确定 → 地图。"""
    m = lib.mark()
    focus()
    a3geo.click(*LAUNCHER_START, wait=3.0)
    # 开场影片 op.BIK（3060 帧）。点一下即跳过，多按几次防呆。
    for _ in range(skip_movie):
        lib.click_screen(*a3geo.to_screen(320, 240))
        time.sleep(1.2)
        if any('map view' in msg for _, msg in lib.since(m)):
            break
    focus()
    a3geo.click(*TITLE_START, wait=3.2)
    a3geo.click(*NAME_CONFIRM, wait=4.0)
    time.sleep(2.0)
    log_tail(m)


def talk(rounds=6, at=(320, 300)):
    """连点推进对话，逐张截图。"""
    focus()
    for i in range(rounds):
        lib.click_screen(*a3geo.to_screen(*at))
        time.sleep(1.6)
        print(a3geo.snap('talk%d' % i))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--keep', action='store_true', help='不冷启动')
    ap.add_argument('--talk', action='store_true', help='进图后连点对话')
    ap.add_argument('--shot', default='', help='只截图')
    args = ap.parse_args()

    lib.start_stream()
    if args.shot:
        print(a3geo.snap(args.shot))
        return
    if not args.keep:
        start_app()
    print('geometry:', a3geo.geometry())
    to_map()
    print(a3geo.snap('a3_map'))
    if args.talk:
        talk()
        print(a3geo.snap('a3_talk'))


if __name__ == '__main__':
    main()
