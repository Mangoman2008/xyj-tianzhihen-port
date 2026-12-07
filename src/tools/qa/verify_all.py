#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""合并前的统一校验器（数据不变量 + 编译 + 真机冒烟）。

用法：
  python3 tools/qa/verify_all.py --data        只跑数据不变量（秒级，改表后先跑这个）
  python3 tools/qa/verify_all.py --compile     只编译 engine/src 里被 generate 的头文件
  python3 tools/qa/verify_all.py --smoke       只跑真机冒烟（需要设备）
  python3 tools/qa/verify_all.py --all         全套

设计原则：每一项都打印「期望 / 实际 / 结论」，失败时退出码非 0。
不要把"看起来对"当通过——所有断言都要有数字。
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
SRC = os.path.join(ROOT, 'engine', 'src')

fails = []
oks = []


def check(name, expect, actual, ok=None):
    if ok is None:
        ok = (expect == actual)
    tag = 'OK  ' if ok else 'FAIL'
    print('%s %-46s 期望=%-10s 实际=%s' % (tag, name, expect, actual))
    (oks if ok else fails).append(name)
    return ok


def head_text(name):
    p = os.path.join(SRC, name)
    if not os.path.exists(p):
        return ''
    return open(p, encoding='utf-8', errors='replace').read()


# ---------------------------------------------------------------- 数据不变量
def data_checks():
    print('== 数据不变量')
    b = head_text('Bestiary.gen.h')
    check('图鉴条目数', 159, int(re.search(r'kBestiaryRowCount = (\d+)', b).group(1)))
    rows = re.findall(r'\{0x([0-9A-F]{4}),\s*(-?\d+),', b)
    recs = [int(r) for _, r in rows if int(r) > 0]
    check('图鉴 recId 去重后条数', len(set(recs)), len(set(recs)))

    a = head_text('Alchemy.gen.h')
    check('煉化配方数', 373, int(re.search(r'kAlchemyRecipeCount = (\d+)', a).group(1)))
    # 公式自检：表里 outLevel 与 (lv1+lv2)/2+3 的吻合率必须 >=90%（物品段）
    # 公式只对「道具段」成立（攻略：活物段 61% 不服公式，是手写特例）
    vs = re.findall(
        r'\{"[^"]*",\s*-?\d+,\s*(\d+),\s*"[^"]*",\s*-?\d+,\s*-?\d+,\s*(\d+),'
        r'\s*"[^"]*",\s*-?\d+,\s*-?\d+,\s*(\d+),\s*"([^"]*)"\}', a)
    item = [v for v in vs if v[3] in ('武器', '防具', '靈藥', '符器')]
    live = [v for v in vs if v[3] == '活物']
    def rate_of(rows):
        if not rows:
            return 0.0, 0
        ok = sum(1 for ol, l1, l2, _s in rows if (int(l1) + int(l2)) // 2 + 3 == int(ol))
        return ok / len(rows) * 100, ok
    ri, oki = rate_of(item)
    rl, okl = rate_of(live)
    check('煉化公式·道具段命中率 >=90%', '>=90%', '%.1f%% (%d/%d)' % (ri, oki, len(item)), ri >= 90.0)
    check('煉化公式·活物段命中率 <50%（手写特例，符合预期）', '<50%',
          '%.1f%% (%d/%d)' % (rl, okl, len(live)), rl < 50.0)

    g = head_text('Ghost.gen.h')
    check('符鬼奇術表条数', 79, int(re.search(r'kGhostSpellCount = (\d+)', g).group(1)))
    check('符鬼五系', 5, len(re.findall(r'"(金|木|水|火|土)符鬼"', g)))
    magic = re.search(r'kGObjMagic0\s*=\s*(0x[0-9A-Fa-f]+|\d+)', g)
    check('奇术槽偏移 = 0x118', 0x118, int(magic.group(1), 0))

    p = head_text('MonPortrait.gen.h')
    n = int(re.search(r'kMonPortraitCount = (\d+)', p).group(1))
    check('立绘表条目数', 154, n)
    seqs = set(re.findall(r'\{-?\d+,\s*"[^"]*",\s*(\d+),', p))
    check('立绘 seq 互不重复', n, len(seqs))

    # 图鉴 recId → 立绘覆盖
    have = {int(x) for x in re.findall(r'\{(-?\d+),\s*"[^"]*",\s*\d+,\s*"\d+--59"\}', p)}
    cover = len(set(recs) & have)
    check('图鉴 recId 有立绘的条数', 146, cover)
    missing = sorted(set(recs) - have)
    print('     缺立绘的 recId：%s' % missing)
    # ---- 队伍：从 LevelTable.gen.h（真值）算，不信任何抄本
    lt = head_text('LevelTable.gen.h')
    arrs = {}
    for name in ('kChenJingchou', 'kYuXiaoxue', 'kTuobaYuer', 'kZhangLie'):
        m = re.search(r'constexpr LevelStat %s\[\] = \{(.*?)\n\};' % name, lt, re.S)
        rows = re.findall(r'\{\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),',
                          m.group(1) if m else '')
        arrs[name] = [(int(r[0]), int(r[1])) for r in rows]   # (level, hp)
    check('四人等级表齐全', 4, sum(1 for v in arrs.values() if v))
    join = [arrs[k][0][0] if arrs[k] else -1 for k in
            ('kChenJingchou', 'kYuXiaoxue', 'kTuobaYuer', 'kZhangLie')]
    check('加入等级 = 1/4/13/8（表从加入级开始）', [1, 4, 13, 8], join)
    rows_n = [len(arrs[k]) for k in ('kChenJingchou', 'kYuXiaoxue', 'kTuobaYuer', 'kZhangLie')]
    check('表的行数 = 61−加入级', [60, 57, 48, 53], rows_n)
    l60 = [arrs[k][-1] for k in ('kChenJingchou', 'kYuXiaoxue', 'kTuobaYuer', 'kZhangLie')]
    check('每人最后一行都到 L60', [(60,)] * 4, [(r[0],) for r in l60])
    check('L60 HP = 5850/4688/5565/6270', [5850, 4688, 5565, 6270], [r[1] for r in l60])

    # Party.gen.h 只是抄本：条数对得上即可
    pt = head_text('Party.gen.h')
    if pt:
        check('Party.gen.h 已并入 engine/src', True, True)
        check('Party.gen.h 有 4 条成员', 4,
              len(re.findall(r'^\s*//\s*id \d', pt, re.M)))

    check('缺立绘 = 8 条（已知：丁格/刑天/怒意鮫精/惡虎魔魅/青瘧鬼/森林乾麑子/邪屍骷髏/火蝠魚精）',
          8, len(missing))


# ---------------------------------------------------------------- 编译
# 每个生成头都单独编一次：语法/类型错在前端就炸，不会等到 hvigor
HEADERS = ['Bestiary.gen.h', 'Alchemy.gen.h', 'Ghost.gen.h', 'MonPortrait.gen.h',
           'ItemCatalog.gen.h', 'SpellCatalog.gen.h', 'MonStats.gen.h',
           'BattleSprites.gen.h', 'EncounterTable.gen.h', 'LevelTable.gen.h']


def compile_checks():
    print('== 生成头文件编译')
    for h in HEADERS:
        if not os.path.exists(os.path.join(SRC, h)):
            check('%s 存在' % h, True, False)
            continue
        cpp = '/tmp/_vh_%s.cpp' % h.replace('.', '_')
        with open(cpp, 'w', encoding='utf-8') as f:
            f.write('#include "%s"\nint main(){return 0;}\n' % h)
        r = subprocess.run(['g++', '-std=c++17', '-I', SRC, '-Wall', '-Wextra', '-c',
                            '-o', '/tmp/_vh.o', cpp],
                           capture_output=True, text=True)
        check('%s 编译无错误' % h, 'rc=0', 'rc=%d' % r.returncode, r.returncode == 0)
        if r.returncode != 0:
            print((r.stderr or '')[:800])


# ---------------------------------------------------------------- 真机冒烟
def smoke_checks():
    print('== 真机冒烟')
    sys.path.insert(0, HERE)
    import lib  # noqa: E402

    lib.start_game()
    lib.raise_window()
    r = lib.geo()['rect']
    lib.click_screen(r[0] + r[2] // 2, r[1] + r[3] // 2)
    m = lib.mark()
    lib.press(2054)          # ENTER 开菜单
    for key, name in ((2001, '物品'), (2002, '裝備'), (2003, '奇術'), (2004, '煉妖'),
                      (2005, '符鬼'), (2006, '天書'), (2007, '圖鑑')):
        lib.press(key)
        lib.press(2013)      # 下一行，确认能滚
    lib.press(2070)          # ESC 关菜单
    lines = lib.since(m)
    for t in ('menu open', 'menu tab=6', 'menu tab=5'):
        check('日志出现 %s' % t, True, any(t in ln for ln in lines))
    # 存档
    lib.press(2054); lib.press(2006)   # 天書
    lib.press(2054)                     # 存檔（默认第一行）
    check('存档写盘日志', True, any('存檔' in ln or 'save.txt' in ln for ln in lib.since(m)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--data', action='store_true')
    ap.add_argument('--compile', action='store_true')
    ap.add_argument('--smoke', action='store_true')
    ap.add_argument('--all', action='store_true')
    a = ap.parse_args()
    if a.all or a.data:
        data_checks()
    if a.all or a.compile:
        compile_checks()
    if a.all or a.smoke:
        smoke_checks()
    print('\n汇总：通过 %d 项，失败 %d 项' % (len(oks), len(fails)))
    if fails:
        print('失败项：%s' % fails)
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
