#!/bin/bash
# 天之痕 · 逐图真机回归
#   ./maptest.sh --map 16        单图，出一份 JSON（m<map>.json）+ 屏幕上的明细
#   ./maptest.sh --batch         跑样本图，出 map_results.json + map_results.md
#   ./maptest.sh --batch --maps 8,16,24
#   ./maptest.sh --map 16 --exit 额外把角色放进出口矩形验证切图
set -u
cd "$(dirname "$0")" || exit 1
exec python3 -u maptest.py "$@"
