#!/bin/sh
# 把 patches/0*.patch 应用到 work/OpenSWD3e（幂等：已打过的会跳过）。
# 用法：sh tools/data/stats/a3ohos_probe/patches/apply.sh
set -e
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$here/../work/OpenSWD3e"
for p in "$here"/0*.patch; do
    if git apply --check "$p" 2>/dev/null; then
        git apply "$p"
        echo "applied $(basename "$p")"
    elif git apply --reverse --check "$p" 2>/dev/null; then
        echo "already applied $(basename "$p")"
    else
        echo "FAILED (neither applies nor reverses) $(basename "$p")" >&2
        exit 1
    fi
done
