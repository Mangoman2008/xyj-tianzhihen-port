#!/usr/bin/env python3
"""战斗命令逐项测试（接在 btest.py 进战斗之后的状态上）"""
import json
import os
import re
import sys
import time

import lib

K = {"W": 2039, "A": 2017, "S": 2035, "D": 2020, "SPACE": 2050,
     "ENTER": 2054, "ESC": 2070, "B": 2018, "T": 2077}
HERE = lib.HERE


def key(name, n=1, gap=0.5):
    for _ in range(n):
        lib.press(K[name])
        time.sleep(gap)


def sel_cmd(idx):
    """命令菜单高亮从 0 开始，按 S 下移"""
    key("S", idx, gap=0.35)


def cmd(name, idx):
    m = lib.mark()
    sel_cmd(idx)
    key("ENTER")
    time.sleep(0.9)
    p1 = lib.shot("b_%s_target" % name)[0] if idx == 0 else None
    if idx == 0:                    # 攻击要先选目标
        key("ENTER")
    time.sleep(1.6)
    p2 = lib.shot("b_%s_%s" % (name, "done"))[0]
    logs = [msg for _, msg in lib.since(m) if "battle:" in msg]
    return {"cmd": name, "sel": idx, "logs": logs, "shot": p2,
            "target_shot": p1}


if __name__ == "__main__":
    lib.start_stream()
    lib.geometry()
    out = {}
    # 当前应该已经在 BT_COMMAND
    out["item_full"] = cmd("item_full", 2)      # HP 满 → 体力已满
    out["attack"] = cmd("attack", 0)
    out["magic"] = cmd("magic", 1)
    out["defend"] = cmd("defend", 3)
    out["item_heal"] = cmd("item_heal", 2)      # 挨打后 HP 不满 → 回复
    out["flee"] = cmd("flee", 4)
    for k, v in out.items():
        print("==", k, v["logs"], flush=True)
    json.dump(out, open(os.path.join(HERE, "battle_cmds.json"), "w"), ensure_ascii=False, indent=1)
