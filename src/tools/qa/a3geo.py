#!/usr/bin/env python3
"""A3 屏幕坐标换算：窗口矩形(hidumper) + sdlwin(hilog) + 4:3 letterbox → 640x480 逻辑坐标↔屏幕坐标。"""
import os, re, json, time
import lib

def geometry(verbose=False):
    rect = None
    for _ in range(3):
        rect = lib.find_rect()
        if rect: break
        time.sleep(1.5)
    if rect is None:
        raise RuntimeError('窗口矩形取不到')
    h = None
    for ts, msg in reversed(lib.since(0)):
        m = re.search(r'sdlwin=(\d+)x(\d+)', msg)
        if m:
            h = int(m.group(2)); w0 = int(m.group(1)); break
    if h is None:
        h = rect[3] - 81; w0 = rect[2]
    cw = rect[2]
    cy = rect[1] + rect[3] - h
    # 4:3 letterbox：SDL 按 min(scaleX, scaleY) 缩放 640x480
    sc = min(cw / 640.0, h / 480.0)
    vw, vh = 640 * sc, 480 * sc
    vx = rect[0] + (cw - vw) / 2.0
    vy = cy + (h - vh) / 2.0
    g = {'rect': rect, 'sdlwin': [w0, h], 'client': [rect[0], cy, cw, h],
         'vx': vx, 'vy': vy, 'vw': vw, 'vh': vh, 'scale': sc}
    if verbose: print(json.dumps(g, indent=1))
    return g

def to_screen(lx, ly):
    g = geometry()
    return (int(round(g['vx'] + lx * g['vw'] / 640.0)),
            int(round(g['vy'] + ly * g['vh'] / 480.0)))

def click(lx, ly, wait=1.5):
    sx, sy = to_screen(lx, ly)
    lib.click_screen(sx, sy)
    time.sleep(wait)
    return sx, sy

def snap(name, sc=1300):
    from PIL import Image
    lib.sh('snapshot_display -f /data/local/tmp/qa.jpeg')
    p = 'shots/%s.jpg' % name
    lib.run(['file', 'recv', '/data/local/tmp/qa.jpeg', p])
    im = Image.open(p)
    im.resize((sc, int(im.size[1] * sc / im.size[0]))).save('shots/%s_s.jpg' % name, quality=88)
    return p

CAL = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'logs', 'a3cal.json')


def _clicks(mark):
    out = []
    for ts, msg in lib.since(mark):
        m = re.search(r"click win=(-?\d+),(-?\d+) logical=(-?\d+),(-?\d+)", msg)
        if m:
            out.append(tuple(int(g) for g in m.groups()))
    return out


def calibrate(force=False):
    """A3 每次点击都会打 `click win=x,y logical=lx,ly`。用两次点击解出 屏幕→逻辑 的线性映射，
    存到 logs/a3cal.json；窗口矩形变了就重解。比猜 letterbox 靠谱（最大化/窗口化会变）。"""
    g = geometry()
    if not force and os.path.exists(CAL):
        try:
            c = json.load(open(CAL))
            if c.get('rect') == g['rect']:
                return c
        except Exception:
            pass
    pts = [(2400, 1400), (2600, 1600)]
    got = []
    for (sx, sy) in pts:
        m = lib.mark()
        lib.click_screen(sx, sy)
        time.sleep(0.7)
        found = _clicks(m)
        if found:
            got.append((sx, sy, found[-1][2], found[-1][3]))
    if len(got) < 2 or got[0][0] == got[1][0] or got[0][1] == got[1][1]:
        return None
    (x1, y1, lx1, ly1), (x2, y2, lx2, ly2) = got[:2]
    ax = (lx2 - lx1) / float(x2 - x1)
    bx = lx1 - ax * x1
    ay = (ly2 - ly1) / float(y2 - y1)
    by = ly1 - ay * y1
    cal = {'rect': g['rect'], 'ax': ax, 'bx': bx, 'ay': ay, 'by': by, 'samples': got}
    json.dump(cal, open(CAL, 'w'), indent=1)
    return cal


def to_screen_cal(lx, ly):
    c = calibrate()
    if c is None:
        return to_screen(lx, ly)
    return (int(round((lx - c['bx']) / c['ax'])), int(round((ly - c['by']) / c['ay'])))


def click_cal(lx, ly, wait=1.4):
    sx, sy = to_screen_cal(lx, ly)
    lib.click_screen(sx, sy)
    time.sleep(wait)
    return sx, sy

if __name__ == '__main__':
    geometry(True)
