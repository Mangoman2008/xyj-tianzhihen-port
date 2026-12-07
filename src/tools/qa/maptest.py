#!/usr/bin/env python3
"""逐图回归：--map N 单图出 JSON；--batch 跑样本汇总。

每张图一次启动，做以下几件事（能做的都做，做不了的记「未测」）：
  1) 背景：读 chunk map= 与截图亮度（是否黑屏）
  2) NPC 数：读 npc map= drawn/skipped
  3) 对话：站到 NPC 旁边按空格，期望 talk role=
  4) 朝向+行走：8 个方向点按，读 dir= 与位移；N/S、E/W 角色图必须不同
  5) 碰撞：点按撞墙，期望 walk blocked（撞不到就记「未撞到」）
  6) 边界：所有采样 pos 必须在 [12,W-12]x[8,H-4] 内
  7) 出口：--exit 时把角色放到出口矩形里，期望 trigger ... -> map N
用法：
  python3 maptest.py --map 16 [--exit]
  python3 maptest.py --batch [--maps 8,10,16]
"""
import argparse
import json
import os
import re
import sys
import time

from PIL import Image, ImageChops

import lib

HERE = lib.HERE

# ---------- 从生成的表里读元数据 ----------
def load_meta():
    root = os.path.join(HERE, "..", "..", "engine", "src")
    grids = {}
    for a, b, c in re.findall(r"\{(\d+),\s*(\d+),\s*(\d+)\}",
                              open(os.path.join(root, "MapGrid.gen.h")).read()):
        grids[int(a)] = (int(b), int(c))
    npcs = {}
    for t in re.findall(r"\{(\d+),\s*(\d+),\s*(\d+),\s*(-?\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\}",
                        open(os.path.join(root, "MapNpcs.gen.h")).read()):
        m = int(t[0])
        npcs.setdefault(m, []).append({"role": int(t[1]), "gx": int(t[4]), "gy": int(t[5])})
    links = []
    for l in re.findall(
            r"\{(\d+),\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,\s*(\d+),\s*([\d.]+)f,\s*([\d.]+)f\}",
            open(os.path.join(root, "MapLinks.gen.h")).read()):
        links.append({"from": int(l[0]), "to": int(l[5]), "tx": float(l[6]), "ty": float(l[7]),
                      "gx0": float(l[1]), "gy0": float(l[2]),
                      "gx1": float(l[3]), "gy1": float(l[4])})
    names = {int(i): s for i, s in json.load(open(os.path.join(HERE, "..", "data", "map_names.json")))}
    return grids, npcs, links, names


GRIDS, NPCS, LINKS, NAMES = load_meta()


def outs(mid):
    return [l for l in LINKS if l["from"] == mid]


def ins(mid):
    return [l for l in LINKS if l["to"] == mid]


def spawn_for(mid, want_npc=True):
    """优先放到 NPC 旁（2 格）以便测对话，否则用进图点，再否则用地图中心"""
    w, h = GRIDS.get(mid, (40, 30))
    if want_npc and NPCS.get(mid):
        n = NPCS[mid][0]
        gx = min(max(n["gx"], 0), w - 1)
        gy = n["gy"] + 2 if n["gy"] + 2 <= h - 1 else max(n["gy"] - 2, 0)
        return gx, gy, "npc(%d,%d)" % (n["gx"], n["gy"])
    if ins(mid):
        l = ins(mid)[0]
        return l["tx"], l["ty"], "link-in(map%d)" % l["from"]
    return w // 2, h // 2, "center"


def char_logical(px, py, mapw, maph):
    return lib.map_to_logical(px, py, mapw, maph)


def bright(path):
    im = lib.open_img(path).convert("L")
    g = lib.geo()
    x0 = g["rect"][0] + 40
    y0 = g["contentTop"] + g["offY"] + 40
    x1 = g["rect"][0] + g["rect"][2] - 40
    y1 = g["contentTop"] + g["offY"] + 680 * g["scale"]
    im = im.crop((int(x0), int(y0), int(x1), int(y1)))
    hh = im.histogram()
    tot = sum(hh)
    return round(sum(i * v for i, v in enumerate(hh)) / max(1, tot), 1)


def diff2(a, b):
    ia = lib.open_img(a).convert("L").resize((64, 64))
    ib = lib.open_img(b).convert("L").resize((64, 64))
    h = ImageChops.difference(ia, ib).histogram()
    return round(sum(i * v for i, v in enumerate(h)) / max(1, sum(h)), 2)


def read_meta_logs(lines, mid):
    """只认目标地图的日志：启动时会先默认加载 map 8，别被它带跑"""
    out = {"chunk": None, "npc": None, "font": None, "loaded": None}
    for ts, msg in lines:
        if ("chunk map=%d " % mid) in msg:
            out["chunk"] = msg
        elif ("npc map=%d " % mid) in msg:
            out["npc"] = msg
        elif "chinese font loaded" in msg:
            out["font"] = msg
        elif ("map loaded id=%d " % mid) in msg:
            out["loaded"] = msg
    return out


def parse_chunk(msg):
    m = re.search(r"chunk map=(\d+) (\d+)x(\d+) cells -> (\d+)x(\d+) px.*blocked=(\d+)", msg or "")
    if not m:
        return None
    return {"w": int(m.group(2)), "h": int(m.group(3)),
            "px_w": int(m.group(4)), "px_h": int(m.group(5)), "blocked": int(m.group(6))}


def parse_npc(msg):
    m = re.search(r"npc map=(\d+) drawn=(\d+) skipped=(\d+)", msg or "")
    if not m:
        return None
    return {"drawn": int(m.group(2)), "skipped": int(m.group(3))}


DIRS = [("N", 0, -1), ("S", 0, 1), ("E", 1, 0), ("W", -1, 0),
        ("NE", 1, -1), ("SW", -1, 1), ("NW", -1, -1), ("SE", 1, 1)]


def run_map(mid, do_exit=False, verbose=True):
    rec = {"map": mid, "name": NAMES.get(mid, ""), "grid": GRIDS.get(mid),
           "npc_expected": len(NPCS.get(mid, [])), "ok": {}, "fail": [],
           "logs": {}, "shots": {}, "notes": []}
    gx, gy, why = spawn_for(mid)
    rec["spawn"] = [gx, gy, why]
    for attempt in range(2):
        m = lib.mark()          # 必须在 start 之前：启动日志要在窗口内
        try:
            lib.start_game(mid, gx, gy)
        except Exception as e:
            rec["fail"].append("启动失败: %s" % e)
            print("map %d 启动失败: %s" % (mid, e), flush=True)
            return rec
        ready = lib.wait_for(r"ready map=|map tsw load failed|chunk .* lzo failed", m, timeout=25)
        if not ready:
            continue
        lines0 = lib.since(m)
        mm0 = re.search(r"map loaded id=%d .*grid=\(([\d.]+),([\d.]+)\)" % mid, " ".join(t for _, t in lines0))
        if mm0 and abs(float(mm0.group(1)) - gx) <= 1.5 and abs(float(mm0.group(2)) - gy) <= 1.5:
            break
        if attempt == 0:
            rec["notes"].append("出生点没生效，重试一次启动")
    lines = lib.since(m)
    meta = read_meta_logs(lines, mid)
    rec["logs"] = {k: v for k, v in meta.items() if v}
    ch = parse_chunk(meta["chunk"])
    npc = parse_npc(meta["npc"])
    rec["chunk"] = ch
    rec["npc"] = npc
    if not ready:
        rec["fail"].append("没有 ready map= 日志（加载失败）")
        print("map %d 加载失败（无 ready map=）" % mid, flush=True)
        return rec
    mw, mh = (ch["px_w"], ch["px_h"]) if ch else (1280, 960)
    rec["map_px"] = [mw, mh]
    m0 = re.search(r"pos=\((-?[\d.]+),(-?[\d.]+)\)", meta["loaded"] or "")
    mg = re.search(r"grid=\(([\d.]+),([\d.]+)\)", meta["loaded"] or "")
    if mg:
        rec["loaded_grid"] = [float(mg.group(1)), float(mg.group(2))]
        if abs(float(mg.group(1)) - gx) > 1.5 or abs(float(mg.group(2)) - gy) > 1.5:
            rec["fail"].append("出生点不符：期望(%d,%d) 实际(%s,%s)"
                               % (gx, gy, mg.group(1), mg.group(2)))
    last_known = [float(m0.group(1)), float(m0.group(2))] if m0 else [mw / 2, mh / 2]

    # ---- 背景 ----
    p, md5 = lib.shot("m%d_bg" % mid)
    rec["shots"]["bg"] = p
    rec["bg_brightness"] = bright(p)
    rec["ok"]["背景"] = bool(ch and rec["bg_brightness"] > 12)
    if not rec["ok"]["背景"]:
        rec["fail"].append("背景异常: chunk=%s 亮度=%s" % (bool(ch), rec["bg_brightness"]))

    # ---- NPC 数 ----
    if npc is not None:
        rec["ok"]["NPC数"] = True
    else:
        rec["ok"]["NPC数"] = False
        rec["notes"].append("日志里没有 npc map= 行")

    # ---- 对话 ----
    talk = {"ok": False, "role": None}
    if NPCS.get(mid):
        lp = lib.last_pos(lib.since(m))
        if lp:
            last_known = [lp[1]["px"], lp[1]["py"]]
        lx, ly = char_logical(last_known[0], last_known[1], mw, mh)
        mm = lib.mark()                 # 从聚焦点击前开始算窗口（点角色可能直接点到 NPC）
        lib.tap_ok(lx, ly)              # 点角色自己聚焦（确认点进了游戏）
        time.sleep(0.5)
        lib.press(2050)                 # 空格：开对话或翻页
        time.sleep(1.0)
        tl1 = lib.greps(r"talk|dlg draw", lib.since(mm))
        # 关掉对话（页数已知就按页数按），再按一次空格走"空格触发"这条路，拿 talk role= 日志
        npg = 14
        mnp = re.search(r"lines=(\d+)", " ".join(tl1))
        if mnp:
            npg = min(int(mnp.group(1)) + 1, 16)
        for _ in range(npg):
            lib.press(2050)
            time.sleep(0.15)
        time.sleep(0.6)
        mm2 = lib.mark()
        lib.press(2050)
        time.sleep(1.0)
        tl2 = lib.greps(r"talk|dlg draw", lib.since(mm2))
        talk["logs"] = tl1 + tl2
        tl1 = [t for t in tl1 if "talk" in t or "dlg draw" in t]
        tl2 = [t for t in tl2 if "talk" in t or "dlg draw" in t]
        talk["dlg_draw"] = [t for t in (tl1 + tl2) if "dlg draw" in t][:4]
        talk["ok"] = any("talk" in t for t in (tl1 + tl2))
        talk["space_ok"] = any("talk role=" in t for t in tl1 + tl2)
        talk["how"] = "space" if talk["space_ok"] else ("click" if talk["ok"] else None)
        m3 = re.search(r"role=(\d+)", (tl2 or tl1)[0]) if (tl2 or tl1) else None
        talk["role"] = int(m3.group(1)) if m3 else None
        if talk["ok"]:
            talk["shot"] = lib.shot("m%d_talk" % mid)[0]
            lp2 = lib.last_pos(lib.since(m))
            if lp2:
                last_known = [lp2[1]["px"], lp2[1]["py"]]
            ax, ay = char_logical(last_known[0], last_known[1], mw, mh)
            lib.tap(min(max(ax + 220, 20), 1260), min(max(ay, 20), 700))
            time.sleep(2.6)
        else:
            rec["notes"].append("空格没触发对话（%s 旁）" % why)
    else:
        talk["ok"] = None
        rec["notes"].append("这张图数据里没有 NPC，对话未测")
    rec["ok"]["对话"] = talk["ok"]
    rec["talk"] = talk

    # ---- 朝向 + 行走 + 碰撞 ----
    # 不做相机换算：直接点屏幕四边/四角 = 让角色往那个方向走，点在哪不重要，方向才重要
    # （相机被地图边界钳住时角色不在屏幕正中，按角色位置算反而会算错）
    dirs = {}
    blocked_logs = []

    def screen_of(pos):
        return char_logical(pos[0], pos[1], mw, mh)

    # 先把角色往地图中间走两步：贴边时相机被钳住、点屏幕边缘的目标点几乎等于原地，测不出朝向
    for _ in range(4):
        cs0 = screen_of(last_known)
        if 150 <= cs0[0] <= 1130 and 150 <= cs0[1] <= 560:
            break
        tx0 = min(max(cs0[0] + (640 - cs0[0]) * 0.9, 20), 1260)
        ty0 = min(max(cs0[1] + (360 - cs0[1]) * 0.9, 20), 700)
        lib.tap_ok(tx0, ty0)
        time.sleep(2.6)
        lp0 = lib.last_pos(lib.since(m))
        if lp0:
            last_known = [lp0[1]["px"], lp0[1]["py"]]
    rec["char_screen"] = [round(v, 1) for v in screen_of(last_known)]

    for name, dx, dy in DIRS:
        cs = screen_of(last_known)
        tx = min(max(cs[0] + dx * 65, 12), 1268)
        ty = min(max(cs[1] + dy * 65, 12), 708)
        ok, mm = lib.tap_ok(tx, ty)
        time.sleep(3.0)
        ls = lib.since(mm)
        got = None
        # 等到"点按之后"的 pos 日志（最多再等 4s），避免读到上一个方向
        for _ in range(8):
            ls = lib.since(mm)
            cand = [(ts, msg) for ts, msg in ls if "pos=(" in msg]
            if cand:
                got = lib.last_pos(ls)
                if got:
                    break
            time.sleep(0.5)
        if not ok or not lib.greps(r"walk to|talk\(click\)", ls):
            rec["notes"].append("%s 方向点按没进游戏" % name)
        blocked_logs += lib.greps(r"walk blocked", ls)
        dirs[name] = {"dir": got[1]["dir"] if got else None,
                      "pos": [got[1]["px"], got[1]["py"]] if got else None,
                      "anchor": lib.greps(r"touch down anchor", ls)[-1:],
                      "walk": lib.greps(r"walk to|talk\(click\)", ls)[-1:]}
        if got:
            last_known = [got[1]["px"], got[1]["py"]]
        if name in ("N", "S", "E", "W"):
            try:
                sh, _ = lib.shot("m%d_%s" % (mid, name))
                dirs[name]["shot"] = sh
                if got:
                    lx, ly = char_logical(got[1]["px"], got[1]["py"], mw, mh)
                    dirs[name]["crop"] = lib.char_crop_path("m%d_%s" % (mid, name), lx, ly)
            except Exception as e:
                rec["notes"].append("%s 截图失败: %s" % (name, e))
    rec["dirs"] = dirs
    # 点在 NPC 上会被当成说话（不走路、不转身），这种方向不算"朝向错"，只记跳过
    skipped = [d for d in dirs if any("talk(click)" in x for x in dirs[d].get("walk", []))]
    names = [d for d in dirs if dirs[d]["dir"] and d not in skipped]
    wrong = [d for d in names if dirs[d]["dir"] != d]
    rec["ok"]["朝向"] = bool(names) and not wrong
    rec["dir_skipped"] = skipped
    if wrong:
        rec["fail"].append("朝向错: %s" % wrong)
    # 视觉差异
    diffs = {}
    try:
        diffs["N_S"] = diff2(dirs["N"]["crop"], dirs["S"]["crop"])
        diffs["E_W"] = diff2(dirs["E"]["crop"], dirs["W"]["crop"])
    except Exception as e:
        rec["notes"].append("角色裁剪对比失败: %s" % e)
    rec["dir_diff"] = diffs
    if diffs and (diffs.get("N_S", 99) < 3 or diffs.get("E_W", 99) < 3):
        rec["fail"].append("N/S 或 E/W 角色图几乎一样: %s" % diffs)

    moved = any(d["pos"] for d in dirs.values())
    rec["ok"]["碰撞"] = True if blocked_logs else "未撞到"
    rec["blocked_logs"] = blocked_logs[:5]
    if not moved:
        rec["notes"].append("8 个方向都没有位移（可能出生点被围死）")

    rec["switched"] = lib.greps(r"trigger .* -> map|map loaded id=", lib.since(m))[-2:]
    if any("trigger" in x for x in rec["switched"]):
        rec["notes"].append("测试中发生了切图，pos 越界判据不可靠")

    # ---- 边界 ----
    w, h = GRIDS.get(mid, (40, 30))
    bad = [d["pos"] for d in dirs.values()
           if d["pos"] and not (12 <= d["pos"][0] <= mw - 12 and 8 <= d["pos"][1] <= mh - 4)]
    rec["ok"]["边界"] = not bad
    if bad:
        rec["fail"].append("pos 越界: %s" % bad)

    # ---- 出口 ----
    o = [l for l in outs(mid) if l["to"] > 0]
    rec["exit_count"] = len(o)
    rec["ok"]["出口"] = None
    if do_exit and o:
        l = o[0]
        ex = (l["gx0"] + l["gx1"]) / 2.0
        ey = (l["gy0"] + l["gy1"]) / 2.0
        # 站在出口矩形边缘外一格，再往里点
        sx = min(max(l["gx0"] - 3, 1), w - 1) if l["gx0"] > 3 else min(l["gx1"] + 3, w - 1)
        sy = min(max(ey, 1), h - 1)
        try:
            lib.start_game(mid, sx, sy)
        except Exception as e:
            rec["fail"].append("出口测试启动失败: %s" % e)
        else:
            mm = lib.mark()
            time.sleep(1.0)
            lib.tap(640, 360)
            time.sleep(0.5)
            for _ in range(3):
                lib.tap(1274 if l["gx1"] >= l["gx0"] and (l["gx0"] + l["gx1"]) / 2 > w / 2 else 6, 360)
                time.sleep(2.2)
                if lib.greps(r"-> map %d" % l["to"], lib.since(mm)):
                    break
            ls = lib.since(mm)
            hit = lib.greps(r"trigger .* -> map", ls)
            rec["ok"]["出口"] = bool(hit)
            rec["exit_logs"] = hit
            rec["exit_to"] = l["to"]
            rec["shots"]["exit"] = lib.shot("m%d_exit" % mid)[0]
            if not hit:
                rec["fail"].append("出口没触发（期望 -> map %d）" % l["to"])
    elif o:
        rec["notes"].append("有 %d 个出口，本轮未点（加 --exit 才测）" % len(o))
    else:
        rec["notes"].append("这张图没有有效出口数据")

    rec["conclusion"] = "通过" if not rec["fail"] else "失败"
    if verbose:
        print(json.dumps(rec, ensure_ascii=False, indent=1))
    return rec


SAMPLES = [8, 10, 12, 16, 23, 24, 28, 45, 91, 177, 269]


def batch(maps, do_exit):
    out = []
    for mid in maps:
        t0 = time.time()
        try:
            r = run_map(mid, do_exit=do_exit, verbose=False)
        except Exception as e:
            r = {"map": mid, "name": NAMES.get(mid, ""), "fail": ["异常: %s" % e],
                 "conclusion": "失败", "ok": {}, "notes": []}
        r["elapsed"] = round(time.time() - t0, 1)
        out.append(r)
        print("[%d/%d] map %d %s %s (%.0fs)" % (len(out), len(maps), mid, r.get("name", ""),
                                                 r.get("conclusion"), r["elapsed"]), flush=True)
    json.dump(out, open(os.path.join(HERE, "map_results.json"), "w"), ensure_ascii=False, indent=1)
    md = ["# 逐图回归结果", "",
          "| map | 背景 | NPC数 | 碰撞 | 边界 | 出口 | 朝向 | 对话 | 结论 |",
          "|---|---|---|---|---|---|---|---|---|"]
    for r in out:
        ok = r.get("ok", {})
        ch = r.get("chunk")
        bg = "✅ %s" % ("%dx%d" % (ch["w"], ch["h"]) if ch else "?") if ok.get("背景") else "❌"
        npc = r.get("npc")
        npcn = "%d/%d" % (npc["drawn"], r.get("npc_expected", 0)) if npc else "未测"
        col = lambda v: "✅" if v is True else ("未测" if v is None else ("未撞到" if v == "未撞到" else "❌"))
        md.append("| %d %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            r["map"], r.get("name", ""), bg, npcn, col(ok.get("碰撞")), col(ok.get("边界")),
            col(ok.get("出口")), col(ok.get("朝向")), col(ok.get("对话")), r.get("conclusion", "?")))
    txt = "\n".join(md) + "\n"
    open(os.path.join(HERE, "map_results.md"), "w").write(txt)
    print(txt)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--map", type=int)
    ap.add_argument("--batch", action="store_true")
    ap.add_argument("--maps", default="")
    ap.add_argument("--exit", action="store_true")
    a = ap.parse_args()
    lib.start_stream()
    if a.batch:
        maps = [int(x) for x in a.maps.split(",")] if a.maps else SAMPLES
        batch(maps, a.exit)
    elif a.map:
        r = run_map(a.map, do_exit=a.exit)
        json.dump(r, open(os.path.join(HERE, "m%d.json" % a.map), "w"), ensure_ascii=False, indent=1)
    else:
        ap.print_help()
