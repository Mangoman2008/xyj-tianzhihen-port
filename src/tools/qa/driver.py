#!/usr/bin/env python3
"""真机回归驱动：窗口定位 / 逻辑坐标换算 / 点击 / 按键 / 截图 / 日志。

用法（在 tools/qa 下）：
  python3 driver.py win                 # 打印并缓存窗口几何 + 换算参数
  python3 driver.py tap <lx> <ly>       # 按逻辑坐标 1280x720 点击
  python3 driver.py key <code> [hold]   # 按键码
  python3 driver.py shot <name>         # 连拍两张取新帧，存 shots/<name>.jpg
  python3 driver.py log [pattern] [n]   # 抓 hilog（默认过滤 mapscene/save/map/npc）
"""
import json
import os
import re
import subprocess
import sys
import time
import hashlib

TARGET = "127.0.0.1:37919"
HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(HERE, "shots")
GEO_PATH = os.path.join(HERE, "geo.json")
LOGW = 1280
LOGH = 720
os.makedirs(SHOTS, exist_ok=True)


def run(cmd, timeout=30):
    return subprocess.run(["hdc", "-t", TARGET] + cmd, capture_output=True,
                          text=True, timeout=timeout)


def sh(cmd, timeout=30):
    r = run(["shell", cmd], timeout=timeout)
    return (r.stdout or "") + (r.stderr or "")


def window_geometry():
    """返回 {'rect':[x,y,w,h], 'contentTop', 'scale', 'offY'}"""
    out = sh("hidumper -s WindowManagerService -a '-a'")
    rect = None
    for line in out.splitlines():
        if "xyj_all" in line:
            m = re.search(r"\[\s*(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*\]", line)
            if m:
                rect = [int(g) for g in m.groups()]
                break
    if rect is None:
        raise SystemExit("window rect not found")
    # SDL 窗口内容尺寸（日志里 sdlwin=WxH）
    logs = hilog(r"sdlwin=", 400)
    sdl = None
    for _, msg in logs:
        m = re.search(r"sdlwin=(\d+)x(\d+)", msg)
        if m:
            sdl = (int(m.group(1)), int(m.group(2)))
    if sdl is None:
        sdl = (rect[2], rect[3] - 81)
    cw, ch = sdl
    scale = cw / LOGW
    offy = (ch - LOGH * scale) / 2.0
    contentTop = rect[1] + rect[3] - ch
    geo = {"rect": rect, "sdl": [cw, ch], "contentTop": contentTop,
           "scale": scale, "offY": offy,
           "formula": "screenX = rect.x + lx*scale ; screenY = contentTop + offY + ly*scale"}
    with open(GEO_PATH, "w") as f:
        json.dump(geo, f, indent=1)
    return geo


def geo():
    if os.path.exists(GEO_PATH):
        return json.load(open(GEO_PATH))
    return window_geometry()


def l2s(lx, ly):
    g = geo()
    return (int(round(g["rect"][0] + lx * g["scale"])),
            int(round(g["contentTop"] + g["offY"] + ly * g["scale"])))


def tap(lx, ly, how="uitest"):
    sx, sy = l2s(lx, ly)
    if how == "uitest":
        sh(f"uitest uiInput click {sx} {sy}")
    else:
        sh(f"uinput -T -c {sx} {sy}")
    return sx, sy


def press(code, hold=0.06):
    sh(f"uinput -K -d {code}")
    time.sleep(hold)
    sh(f"uinput -K -u {code}")


def hilog(pattern=None, n=400, seconds=3.5):
    """抓一段时间日志，返回 [(ts, msg)]"""
    buf = ""
    try:
        r = subprocess.run(["hdc", "-t", TARGET, "shell", f"hilog -x -n {n}"],
                           capture_output=True, text=True, timeout=seconds + 4,
                           errors="replace")
        buf = r.stdout or ""
    except subprocess.TimeoutExpired as e:
        out = e.stdout or ""
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        buf = out
    lines = buf.splitlines()
    out = []
    for ln in lines:
        if "/SDL/" not in ln and "mapscene" not in ln and "save:" not in ln:
            continue
        m = re.match(r"\d\d-\d\d (\d\d:\d\d:\d\d\.\d+)\s+\d+\s+\d+\s+\w\s+\S+/(\w+):\s*(.*)", ln)
        if m:
            msg = m.group(3).strip()
            if pattern is None or re.search(pattern, msg):
                out.append((m.group(1), msg))
    return out


def shot(name, tries=6):
    """连拍直到出现新帧（md5 与上一张不同）"""
    prev = None
    for i in range(tries):
        sh("snapshot_display -f /data/local/tmp/qa.jpeg")
        time.sleep(0.35)
        local = os.path.join(SHOTS, f"{name}.jpg")
        run(["file", "recv", "/data/local/tmp/qa.jpeg", local])
        if not os.path.exists(local):
            continue
        h = hashlib.md5(open(local, "rb").read()).hexdigest()
        if prev is None or h != prev:
            # 再确认一次不是稳定帧：两张不同才算新
            sh("snapshot_display -f /data/local/tmp/qa2.jpeg")
            time.sleep(0.35)
            local2 = os.path.join(SHOTS, f"{name}._b.jpg")
            run(["file", "recv", "/data/local/tmp/qa2.jpeg", local2])
            h2 = hashlib.md5(open(local2, "rb").read()).hexdigest() if os.path.exists(local2) else None
            os.remove(local2) if os.path.exists(local2) else None
            if h2 and h2 != h:
                return local, h
            prev = h
            time.sleep(0.5)
        else:
            prev = h
            time.sleep(0.4)
    return os.path.join(SHOTS, f"{name}.jpg"), prev


def find_start_button(img_path):
    """在截图里找「开始游戏」金色按钮中心（返回屏幕坐标）"""
    from PIL import Image
    im = Image.open(img_path).convert("RGB")
    W, H = im.size
    px = im.load()
    best = None
    for cy in range(200, H - 100, 3):
        run = 0
        start = None
        for cx in range(200, W - 100, 3):
            r, g, b = px[cx, cy]
            ok = r > 130 and 95 < g < 190 and b < 120 and (r - b) > 55
            if ok:
                if start is None:
                    start = cx
                run += 1
            else:
                if start is not None and run >= 12:
                    if best is None or run > best[3]:
                        best = (start, cy, cx, run)
                start = None
                run = 0
        if start is not None and run >= 12 and (best is None or run > best[3]):
            best = (start, cy, cx, run)
    if best is None:
        return None
    return ((best[0] + best[2]) // 2, best[1])


def start_game(map_id=None, gx=None, gy=None, settle=7.0):
    """force-stop → 写存档 → 启动 → 定位并点「开始游戏」→ 等日志就绪"""
    sh("aa force-stop com.example.xyj_all")
    time.sleep(1.0)
    if map_id is not None:
        sh("printf 'v2 %d %.4f %.4f' > /data/app/el2/100/base/com.example.xyj_all/files/save.txt"
           % (map_id, gx, gy))
    sh("aa start -b com.example.xyj_all -a EntryAbility")
    time.sleep(settle)
    sh("snapshot_display -f /data/local/tmp/qa0.jpeg")
    time.sleep(0.3)
    local = os.path.join(SHOTS, "startpage.jpg")
    run(["file", "recv", "/data/local/tmp/qa0.jpeg", local])
    btn = find_start_button(local)
    if btn is None:
        raise SystemExit("start button not found in " + local)
    sh(f"uitest uiInput click {btn[0]} {btn[1]}")
    time.sleep(3.0)
    window_geometry()  # 进游戏后重新量窗口
    return btn


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "win"
    if cmd == "win":
        print(json.dumps(window_geometry(), indent=1))
    elif cmd == "start":
        args = [int(sys.argv[2]), float(sys.argv[3]), float(sys.argv[4])] if len(sys.argv) > 4 else [None, None, None]
        print("button", start_game(*args))
    elif cmd == "tap":
        print(tap(float(sys.argv[2]), float(sys.argv[3])))
    elif cmd == "key":
        press(int(sys.argv[2]), float(sys.argv[3]) if len(sys.argv) > 3 else 0.06)
    elif cmd == "shot":
        print(shot(sys.argv[2]))
    elif cmd == "log":
        pat = sys.argv[2] if len(sys.argv) > 2 else None
        n = int(sys.argv[3]) if len(sys.argv) > 3 else 500
        for ts, msg in hilog(pat, n):
            print(ts, msg)
    else:
        raise SystemExit("unknown cmd")
