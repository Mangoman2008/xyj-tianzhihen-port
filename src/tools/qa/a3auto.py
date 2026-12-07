#!/usr/bin/env python3
"""A3(OpenSWD3e) 自动化驱动：启动 → 点开始 → 标题 → 命名 → 进图 → 触发对话。
所有输入都走 uitest 注入，不需要人工点。"""
import sys, time, json, subprocess
import lib
from PIL import Image

G = {'x': 511, 'y': 360, 'w': 2098, 'h': 1313}   # 游戏画面在屏幕上的位置（点开始游戏后固定）

def snap(name, sc=1300):
    lib.sh('snapshot_display -f /data/local/tmp/qa.jpeg')
    p = 'shots/%s.jpg' % name
    lib.run(['file', 'recv', '/data/local/tmp/qa.jpeg', p])
    im = Image.open(p)
    im.resize((sc, int(im.size[1] * sc / im.size[0]))).save('shots/%s_s.jpg' % name, quality=88)
    return p

def click(lx, ly):
    """lx,ly 是 1280x720 逻辑坐标（A3 内部 640x480*2）"""
    sx = int(G['x'] + lx / 640.0 * G['w'])
    sy = int(G['y'] + ly / 480.0 * G['h'])
    lib.click_screen(sx, sy)
    return sx, sy

def key(code, wait=0.6):
    lib.sh('uitest uiInput keyEvent %d' % code)
    time.sleep(wait)

def main():
    what = sys.argv[1] if len(sys.argv) > 1 else 'state'
    if what == 'start':
        lib.start_stream()
        lib.sh('aa force-stop com.example.xyj_all'); time.sleep(1.5)
        lib.sh('aa start -b com.example.xyj_all -a EntryAbility'); time.sleep(6)
        p = lib.snap_raw('s0'); b = lib.find_start_button(p); print('launcher btn', b, flush=True)
        lib.click_screen(*b); time.sleep(8)
        snap('a3_launch')
    elif what == 'click':
        print(click(float(sys.argv[2]), float(sys.argv[3])))
        time.sleep(float(sys.argv[4]) if len(sys.argv) > 4 else 1.5)
        snap('a3_clk')
    elif what == 'key':
        key(int(sys.argv[2])); snap('a3_key')
    else:
        snap('a3_state')

if __name__ == '__main__':
    main()
