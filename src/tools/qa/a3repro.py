#!/usr/bin/env python3
"""复现「过场动画卡住」这条路径：地图 → 打陈辅 → 战斗 → 洞穴对话 → 旁白 → STORY01.ANI 过场。

用法：python3 a3repro.py        （先跑 a3play.py 到地图）
"""
import sys
import time

import lib
import a3geo

ATTACK = (268, 190)   # 战斗指令「攻擊」
ENEMY = (100, 232)    # 战斗里选敌人
NPC = (324, 307)      # 地图上的陈辅
CHEST = (496, 267)    # 洞口/宝箱位置，触发洞穴剧情
CENTER = (320, 300)   # 点对话推进


def focus():
    lib.sh('aa start -b com.example.xyj_all -a EntryAbility')
    time.sleep(2.0)


def click(lx, ly, wait=1.4):
    lib.click_screen(*a3geo.to_screen(lx, ly))
    time.sleep(wait)


def watch(mark, pats=('Ani_Open', 'movie', 'video ', 'TalkEnd', 'MAni')):
    out = []
    for ts, msg in lib.since(mark):
        if any(p in msg for p in pats):
            out.append('%s %s' % (ts, msg))
    return out


def main():
    lib.start_stream()
    focus()
    mark = lib.mark()
    print('--- 触发 NPC（进战斗）')
    click(*NPC, wait=6.0)
    for round_ in range(6):
        click(*ATTACK, wait=1.0)
        click(*ENEMY, wait=1.0)
        time.sleep(3.0)
        print('   round', round_)
    print('--- 洞穴剧情')
    click(*CHEST, wait=2.0)
    for _ in range(10):
        click(*CENTER, wait=1.6)
    print('--- 旁白 / 过场')
    for i in range(12):
        click(*CENTER, wait=1.6)
        lines = watch(mark)
        if any('Ani_Open' in l for l in lines):
            break
    for line in watch(mark):
        print(line)
    print(a3geo.snap('a3_ani'))


if __name__ == '__main__':
    main()
