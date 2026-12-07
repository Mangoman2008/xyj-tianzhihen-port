# -*- coding: utf-8 -*-
"""把 map_results.json 组成回归报告的公表格子（给 回归报告.md 用）"""
import json, os

HERE = os.path.dirname(os.path.abspath(__file__))
rs = json.load(open(os.path.join(HERE, 'map_results.json')))


def col(v):
    if v is True:
        return '✅'
    if v is None:
        return '未测'
    if v == '未撞到':
        return '未撞到'
    return '❌'


rows = []
for r in rs:
    ok = r.get('ok', {})
    ch = r.get('chunk')
    npc = r.get('npc')
    exp = r.get('npc_expected', 0)
    bg = ('✅ %dx%d' % (ch['w'], ch['h'])) if ok.get('背景') and ch else '❌'
    npcn = ('%d/%d' % (npc['drawn'], exp)) if npc else '未测'
    if npc and npc.get('skipped'):
        npcn += '（立绘跳%d）' % npc['skipped']
    rows.append((r['map'], r.get('name', ''), bg, npcn,
                 col(ok.get('碰撞')), col(ok.get('边界')), col(ok.get('出口')),
                 col(ok.get('朝向')), col(ok.get('对话')), r.get('conclusion', '?')))

head = '| map | 背景 | NPC数 | 碰撞 | 边界 | 出口 | 朝向 | 对话 | 结论 |\n|---|---|---|---|---|---|---|---|---|'
print(head)
for x in rows:
    print('| %d %s | %s | %s | %s | %s | %s | %s | %s | %s |' % x)
