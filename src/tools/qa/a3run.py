#!/usr/bin/env python3
"""A3 一键自动跑：启动 → 开始游戏 → 标题「起」→ 名字确定 → 进图 → 截图。
不依赖人工点击，全部 uitest/uinput 注入。"""
import sys, time
import lib
from PIL import Image

GX, GY, GW, GH = 511, 360, 2098, 1313   # 640x480 游戏画面在 3120x2080 屏幕上的位置

def snap(name, sc=1300):
    lib.sh('snapshot_display -f /data/local/tmp/qa.jpeg')
    p = 'shots/%s.jpg' % name
    lib.run(['file', 'recv', '/data/local/tmp/qa.jpeg', p])
    im = Image.open(p)
    im.resize((sc, int(im.size[1] * sc / im.size[0]))).save('shots/%s_s.jpg' % name, quality=88)
    return p

def click(lx, ly, wait=1.5):
    sx = int(GX + lx / 640.0 * GW)
    sy = int(GY + ly / 480.0 * GH)
    lib.click_screen(sx, sy)
    time.sleep(wait)
    return sx, sy

def boot(settle=7.0):
    lib.start_stream()
    lib.sh('aa force-stop com.example.xyj_all'); time.sleep(1.5)
    lib.sh('aa start -b com.example.xyj_all -a EntryAbility'); time.sleep(settle)
    p = lib.snap_raw('s0')
    b = lib.find_start_button(p)
    if b is None:
        raise RuntimeError('找不到「开始游戏」按钮')
    lib.click_screen(*b); time.sleep(9)

def to_map():
    click(181, 350, 3.0)      # 标题「起」
    click(407, 318, 4.0)      # 名字框「Ent 確定」
    time.sleep(3)

if __name__ == '__main__':
    m = sys.argv[1] if len(sys.argv) > 1 else 'all'
    if m in ('all', 'boot'):
        boot()
        snap('a3_title')
    if m in ('all', 'map'):
        to_map()
        snap('a3_map')
    if m == 'snap':
        snap(sys.argv[2] if len(sys.argv) > 2 else 'a3_state')
