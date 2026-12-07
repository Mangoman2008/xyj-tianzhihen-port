#!/usr/bin/env python3
"""回归测试公共库：窗口/日志/截图/点击/裁剪。"""
import hashlib
import json
import os
import re
import subprocess
import time

from PIL import Image, ImageDraw

TARGET = "127.0.0.1:37919"
HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(HERE, "shots")
LOGS = os.path.join(HERE, "logs")
os.makedirs(SHOTS, exist_ok=True)
os.makedirs(LOGS, exist_ok=True)
LOGW, LOGH = 1280, 720
LIVE = os.path.join(LOGS, "live.log")


def run(cmd, timeout=40):
    return subprocess.run(["hdc", "-t", TARGET] + cmd, capture_output=True,
                          text=True, timeout=timeout, errors="replace")


def sh(cmd, timeout=40):
    r = run(["shell", cmd], timeout=timeout)
    return (r.stdout or "") + (r.stderr or "")


# ---------- 日志 ----------
def start_stream():
    out = sh("ps -ef | grep 'hilog -T' | grep -v grep")
    if "hilog" in out:
        return
    subprocess.Popen("hdc -t %s shell 'hilog -T APP' > %s 2>&1" % (TARGET, LIVE),
                     shell=True, start_new_session=True)
    time.sleep(2.0)


def mark():
    return os.path.getsize(LIVE) if os.path.exists(LIVE) else 0


def since(m):
    with open(LIVE, "rb") as f:
        f.seek(m)
        data = f.read().decode("utf-8", "replace")
    out = []
    for ln in data.splitlines():
        mm = re.match(r"\d\d-\d\d (\d\d:\d\d:\d\d\.\d+)\s+\d+\s+\d+\s+\w\s+\S+/(\w+):\s*(.*)", ln)
        if mm:
            out.append((mm.group(1), mm.group(3).strip()))
    return out


def wait_for(pattern, m, timeout=20.0):
    """等在 mark 之后出现匹配的行，返回 (ts,msg) 或 None"""
    t0 = time.time()
    while time.time() - t0 < timeout:
        for ts, msg in since(m):
            if re.search(pattern, msg):
                return ts, msg
        time.sleep(0.4)
    return None


def greps(pat, lines):
    return [msg for _, msg in lines if re.search(pat, msg)]


# ---------- 窗口 ----------
GEO = os.path.join(HERE, "geo.json")


def raise_window():
    sh("aa start -b com.example.xyj_all -a EntryAbility")
    time.sleep(2.0)


def find_rect():
    out = sh("hidumper -s WindowManagerService -a '-a'")
    for line in out.splitlines():
        if "xyj_all" in line:
            m = re.search(r"\[\s*(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*\]", line)
            if m:
                return [int(g) for g in m.groups()]
    return None


def geometry():
    """窗口矩形 + 内容区换算；找不到窗口时先 aa start 置前再重试"""
    rect = find_rect()
    for _ in range(3):
        if rect:
            break
        sh("aa start -b com.example.xyj_all -a EntryAbility")
        time.sleep(2.0)
        rect = find_rect()
    if rect is None:
        raise RuntimeError("window rect not found（应用可能已退出）")
    logs = since(mark() - 4000) if os.path.exists(LIVE) else []
    sdl = None
    for ts, msg in logs:
        m = re.search(r"sdlwin=(\d+)x(\d+)", msg)
        if m:
            sdl = (int(m.group(1)), int(m.group(2)))
    if sdl is None:
        sdl = (rect[2], rect[3] - 81)
    cw, ch = sdl
    scale = cw / LOGW
    geo = {"rect": rect, "sdl": [cw, ch], "contentTop": rect[1] + rect[3] - ch,
           "scale": scale, "offY": (ch - LOGH * scale) / 2.0}
    prev = None
    if os.path.exists(GEO):
        try:
            prev = json.load(open(GEO))
        except Exception:
            prev = None
    if prev and prev.get("rect") != geo["rect"]:
        with open(os.path.join(LOGS, "geo_drift.log"), "a") as f:
            f.write("%s %s -> %s\n" % (time.strftime("%H:%M:%S"), prev.get("rect"), geo["rect"]))
    json.dump(geo, open(GEO, "w"), indent=1)
    return geo


def geo():
    if os.path.exists(GEO):
        return json.load(open(GEO))
    return geometry()


def l2s(lx, ly):
    g = geo()
    return (int(round(g["rect"][0] + lx * g["scale"])),
            int(round(g["contentTop"] + g["offY"] + ly * g["scale"])))


# ---------- 输入 ----------
def tap(lx, ly, how="uitest", fresh=True):
    if fresh:
        geometry()          # 铁律：每次点击前重测窗口矩形
    sx, sy = l2s(lx, ly)
    if how == "uitest":
        sh(f"uitest uiInput click {sx} {sy}")
    else:
        sh(f"uinput -T -c {sx} {sy}")
    return sx, sy


def press(code, hold=0.07):
    """一次性按下+抬起（uinput -K 的 -u 在新进程里会被拒，键会卡住）"""
    sh(f"uitest uiInput keyEvent {code}")
    time.sleep(0.3)


def tap_ok(lx, ly, tries=3):
    """点一次并确认真的进了游戏（有 touch down 日志）；没进就置前再来。返回 (ok, 起点 mark)"""
    for i in range(tries):
        m = mark()
        tap(lx, ly)
        for _ in range(6):
            time.sleep(0.2)
            if greps(r"touch down anchor", since(m)):
                return True, m
        sh("aa start -b com.example.xyj_all -a EntryAbility")
        time.sleep(2.2)
        geometry()
    return False, mark()


def focused_window():
    """前台窗口 (name, winId, pid)；解析不了返回 (None, None, None)。"""
    out = sh("hidumper -s WindowManagerService -a '-a'")
    m = re.search(r"Focus window:\s*(\d+)", out)
    if not m:
        return None, None, None
    win = m.group(1)
    for line in out.splitlines():
        f = line.split()
        if len(f) > 3 and f[3] == win and f[1].isdigit():
            return f[0], win, int(f[2])
    return None, win, None


def require_focus():
    """铁律：注入的点击是全局的，游戏窗口不在前台就会点到别的程序上（踩过：点进充值页面）。
    不是我们 app 在前台就 aa start 置前，再确认一次；还是不行就抛异常，绝不盲点。"""
    for _ in range(3):
        name, win, pid = focused_window()
        ours = "com.example.xyj_all" in sh("pidof com.example.xyj_all")
        if name and ("xyj_all" in name or (pid is not None and str(pid) in sh("pidof com.example.xyj_all"))):
            return True
        sh("aa start -b com.example.xyj_all -a EntryAbility")
        time.sleep(2.0)
    raise RuntimeError("前台不是游戏窗口（focus=%r win=%r pid=%r），拒绝点击" % (name, win, pid))


def click_screen(x, y):
    require_focus()
    sh(f"uitest uiInput click {x} {y}")


# ---------- 截图 ----------
def open_img(path, tries=10):
    """hdc file recv 偶尔落盘不完整（沙箱延迟），PIL 打开会 truncated，重试"""
    last = None
    for _ in range(tries):
        try:
            im = Image.open(path)
            im.load()
            return im.convert("RGB")
        except Exception as e:
            last = e
            time.sleep(0.35)
    raise RuntimeError("图片读不出来: %s (%s)" % (path, last))
def snap_raw(name):
    sh("snapshot_display -f /data/local/tmp/qa.jpeg")
    time.sleep(0.35)
    p = os.path.join(SHOTS, name + ".jpg")
    run(["file", "recv", "/data/local/tmp/qa.jpeg", p])
    return p


def _grab(tmp, tries=4):
    """抓一张能打开的截图，失败重试"""
    for _ in range(tries):
        sh("snapshot_display -f /data/local/tmp/qa.jpeg")
        time.sleep(0.3)
        run(["file", "recv", "/data/local/tmp/qa.jpeg", tmp])
        for _ in range(8):
            if os.path.exists(tmp):
                try:
                    open_img(tmp, tries=1).size
                    return True
                except Exception:
                    pass
            time.sleep(0.3)
            run(["file", "recv", "/data/local/tmp/qa.jpeg", tmp])
    return False


def shot(name, tries=4):
    """连拍两张，md5 不同才算新帧"""
    pa = os.path.join(SHOTS, "_a.jpg")
    pb = os.path.join(SHOTS, "_b.jpg")
    p = os.path.join(SHOTS, name + ".jpg")
    for _ in range(tries):
        for f in (pa, pb):
            if os.path.exists(f):
                os.remove(f)
        if not _grab(pa):
            continue
        ha = hashlib.md5(open(pa, "rb").read()).hexdigest()
        if not _grab(pb):
            continue
        hb = hashlib.md5(open(pb, "rb").read()).hexdigest()
        if ha != hb:
            try:
                os.replace(pb, p)
                return p, hb
            except OSError:
                pass
        time.sleep(0.5)
    if os.path.exists(pa):
        try:
            os.replace(pa, p)
            return p, hashlib.md5(open(p, "rb").read()).hexdigest()
        except OSError:
            pass
    raise RuntimeError("截图失败: " + name)


def crop(p, box, out, scale=1):
    im = open_img(p)
    c = im.crop(box)
    if scale != 1:
        c = c.resize((int(c.width * scale), int(c.height * scale)), Image.LANCZOS)
    c.save(out, quality=92)
    return out


def dialog_open(path=None):
    """对话框是否打开：底部黑框左上角附近取色"""
    p = path or snap_raw("_dlg")
    im = open_img(p)
    g = geo()
    x, y = l2s(300, 560)
    px = im.getpixel((x, y))
    return sum(px) < 120


# ---------- 地图坐标 ----------
def map_to_logical(px, py, mapw, maph, vieww=1280, viewh=720, scale=2.0):
    vw, vh = vieww / scale, viewh / scale
    camx = min(max(px - vw / 2, 0.0), max(0.0, mapw - vw))
    camy = min(max(py - vh / 2, 0.0), max(0.0, maph - vh))
    return (px - camx) * scale, (py - camy) * scale


def char_crop_path(name, lx, ly, w=420, h=500):
    g = geo()
    sx = g["rect"][0] + lx * g["scale"]
    sy = g["contentTop"] + g["offY"] + ly * g["scale"]
    p = os.path.join(SHOTS, name + "_char.jpg")
    crop(os.path.join(SHOTS, name + ".jpg"),
         (int(sx - w / 2), int(sy - h + 60), int(sx + w / 2), int(sy + 60)), p)
    return p


def sheet(paths, labels, out, cols=4, cw=420, chh=500, title_h=26):
    rows = (len(paths) + cols - 1) // cols
    im0 = Image.open(paths[0])
    cell_w, cell_h = cw, chh + title_h
    s = Image.new("RGB", (cols * cell_w, rows * cell_h), (18, 18, 18))
    d = ImageDraw.Draw(s)
    for i, (p, lab) in enumerate(zip(paths, labels)):
        im = Image.open(p).convert("RGB")
        im.thumbnail((cell_w, chh))
        cx, cy = (i % cols) * cell_w, (i // cols) * cell_h
        s.paste(im, (cx + (cell_w - im.width) // 2, cy + title_h + (chh - im.height) // 2))
        d.text((cx + 6, cy + 6), lab, fill=(255, 255, 0))
    s.save(out, quality=90)
    return out


def parse_pos(msg):
    m = re.search(r"pos=\((-?[\d.]+),(-?[\d.]+)\) dir=(\w+) moving=(\d) walkTo=(\d)", msg)
    if not m:
        return None
    return {"px": float(m.group(1)), "py": float(m.group(2)), "dir": m.group(3),
            "moving": int(m.group(4)), "walkTo": int(m.group(5))}


def last_pos(lines, after_ts=None):
    best = None
    for ts, msg in lines:
        if "pos=(" not in msg:
            continue
        if after_ts is not None and ts < after_ts:
            continue
        p = parse_pos(msg)
        if p:
            best = (ts, p)
    return best


W_SAFE = 3120.0   # 本机屏幕宽（安全阀用）


def start_game(map_id=None, gx=None, gy=None, settle=8.0, keep_stream=True):
    sh("aa force-stop com.example.xyj_all")
    # 等进程真的没了再写存档，否则游戏自己每 5s 会覆盖回去
    for _ in range(12):
        if "com.example.xyj_all" not in sh("pidof com.example.xyj_all"):
            break
        time.sleep(0.5)
    time.sleep(0.5)
    if map_id is not None:
        want = "v2 %d %.4f %.4f" % (map_id, gx, gy)
        sh("printf '%s' > /data/app/el2/100/base/com.example.xyj_all/files/save.txt" % want)
        got = sh("cat /data/app/el2/100/base/com.example.xyj_all/files/save.txt").strip()
        if got != want:
            sh("printf '%s' > /data/app/el2/100/base/com.example.xyj_all/files/save.txt" % want)
            got = sh("cat /data/app/el2/100/base/com.example.xyj_all/files/save.txt").strip()
        if got != want:
            raise RuntimeError("存档写不进去: 期望 %r 实际 %r" % (want, got))
    sh("aa start -b com.example.xyj_all -a EntryAbility")
    time.sleep(settle)
    # 点「开始游戏」可能点空（窗口漂/页面还没画好），重试几次并确认引擎起来了
    btn = None
    m0 = mark()
    for attempt in range(4):
        p = snap_raw("_start")
        btn = find_start_button(p)
        if btn is None:
            time.sleep(2.0)
            continue
        # 安全阀：按钮中心必须落在**窗口**左半边（删除资源在开始游戏右边）
        try:
            g = geo()
            rect = g["rect"]
            left_ok = btn[0] < rect[0] + rect[2] * 0.62
        except Exception:
            left_ok = btn[0] < W_SAFE * 0.62
        if not left_ok:
            raise RuntimeError("检测到的按钮在窗口右侧，疑似「删除资源」，拒绝点击: %r" % (btn,))
        click_screen(*btn)
        time.sleep(3.0)
        if greps(r"game dir resolved|chunk map=|ready map=", since(m0)):
            break
        # 页面可能被别的窗口压住：先置前再来一次
        sh("aa start -b com.example.xyj_all -a EntryAbility")
        time.sleep(2.5)
    time.sleep(1.0)
    geometry()
    return btn


def find_start_button(img_path):
    im = Image.open(img_path).convert("RGB")
    W, H = im.size
    px = im.load()
    # ⚠ 启动页并排有两个按钮：「开始游戏」(168 宽) 和「删除资源」(112 宽)，
    # 两者都是金色系，按「最宽」挑会在窗口偏移时误点上删除→1.4GB 资源被重下（W53 真踩过）。
    # 现在改成：收集所有候选，取**最靠左**的那个（开始游戏在左），并丢掉中心在屏幕右 62% 之外的候选。
    cands = []
    for cy in range(200, H - 100, 3):
        run = 0
        start = None
        for cx in range(200, W - 100, 3):
            r, g, b = px[cx, cy]
            if r > 130 and 95 < g < 190 and b < 120 and (r - b) > 55:
                if start is None:
                    start = cx
                run += 1
            else:
                if start is not None and run >= 12:
                    cands.append((start, cy, cx, run))
                start = None
                run = 0
        if start is not None and run >= 12:
            cands.append((start, cy, cx, run))
    if not cands:
        return None
    left = [c for c in cands if (c[0] + c[2]) / 2.0 < W * 0.62] or cands
    left.sort(key=lambda c: (c[0], -c[3]))
    best = left[0]
    return ((best[0] + best[2]) // 2, best[1])
