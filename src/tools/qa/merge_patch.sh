#!/bin/bash
# 合并代理交付的补丁：干跑 → 应用 → 编译 → 数据校验 → 失败自动回滚
# 用法：tools/qa/merge_patch.sh <patch文件> [提交说明]
set -euo pipefail
PATCH="${1:?用法: merge_patch.sh <patch> [note]}"
NOTE="${2:-merge}"
cd "$(dirname "$0")/../.."

if [ ! -f "$PATCH" ]; then echo "补丁不存在: $PATCH"; exit 2; fi
echo "== 1) dry-run $PATCH"
patch -p1 --dry-run < "$PATCH" | tail -5

echo "== 2) 备份"
BK="tools/backups/patch-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$BK"
tar cf "$BK/src.tar" engine/src 2>/dev/null
echo "   $BK/src.tar"

echo "== 3) 应用"
patch -p1 < "$PATCH" | tail -5

echo "== 4) 生成头 / 数据不变量"
if ! python3 tools/qa/verify_all.py --data 2>&1 | tail -3; then
  echo "!! 数据校验失败，回滚"; tar xf "$BK/src.tar" -C .; exit 3
fi

echo "== 5) 编译（hvigor，先清 .cxx 因为补丁可能新增 .cpp 文件）"
rm -rf entry/.cxx
BUILD_LOG=/tmp/xyj_build_$$.log
timeout 1500 /storage/Users/currentUser/.deveco/bin/devecocli build >"$BUILD_LOG" 2>&1
BUILD_RC=$?
# 注意：不能把 build 直接管道给 grep -q —— grep 提前退出会 SIGPIPE 杀掉构建，造成假失败
if [ $BUILD_RC -ne 0 ] || ! grep -qE 'Build completed successfully|BUILD SUCCESSFUL' "$BUILD_LOG"; then
  echo "!! 编译失败，回滚"; tar xf "$BK/src.tar" -C .; exit 4
fi
echo "== OK: $NOTE（备份在 $BK）"
