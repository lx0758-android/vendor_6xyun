#!/bin/bash
# 把 vendor/6xyun/patches/aosp/<仓库路径>/ 下的补丁应用到对应仓库。
# 幂等：已应用的补丁会跳过；repo sync 后可以重复执行。
set -e

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
AOSP_ROOT="$ROOT/vendor/6xyun/patches/aosp"

apply_repo() {
    local repo="$1"
    local dir="$ROOT/$repo"
    local p

    if [ ! -d "$dir/.git" ]; then
        echo "[patch] skip $repo (not a git checkout)"
        return 0
    fi

    for p in "$AOSP_ROOT/$repo"/*.patch; do
        [ -e "$p" ] || continue
        if git -C "$dir" apply --reverse --check "$p" >/dev/null 2>&1; then
            echo "[patch] already applied: $repo/$(basename "$p")"
        elif git -C "$dir" apply --check "$p" >/dev/null 2>&1; then
            git -C "$dir" apply "$p"
            echo "[patch] applied: $repo/$(basename "$p")"
        else
            echo "[patch] FAILED: $repo/$(basename "$p")" >&2
            return 1
        fi
    done
}

if [ ! -d "$AOSP_ROOT" ]; then
    echo "[patch] no aosp patches"
    exit 0
fi

while IFS= read -r d; do
    repo=${d#"$AOSP_ROOT"/}
    apply_repo "$repo" || exit 1
done < <(find "$AOSP_ROOT" -name '*.patch' -printf '%h\n' | sort -u)
