"""repo post-sync 钩子入口。

repo 的 post-sync 钩子要求钩子项目根目录下存在 `post-sync.py`，这里只负责
编排；具体逻辑分别在 `.hooks/links.py` 和 `.hooks/patches.py`，两者均可
独立执行。
"""

import os
import sys

# 避免在仓库里生成 __pycache__。
sys.dont_write_bytecode = True

HOOKS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".hooks")
if HOOKS_DIR not in sys.path:
    sys.path.insert(0, HOOKS_DIR)

import links  # noqa: E402  (依赖上面的 sys.path 设置)
import patches  # noqa: E402


def main(*args, **kwargs):
    """repo post-sync 钩子入口。"""
    links.create()
    if not patches.apply():
        print("[post-sync] warning: local patches failed to apply")
    return True