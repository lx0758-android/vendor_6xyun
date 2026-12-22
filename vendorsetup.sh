#!/bin/bash
# 由 build/envsetup.sh source。
#
# 设备软链接与本地补丁由 repo post-sync 钩子（vendor/6xyun/post-sync.py）
# 自动维护；未经过 repo sync 的恢复工作区可手动执行：
#   python3 vendor/6xyun/.hook/patches.py
# 这里不再重复执行，避免每次 source 环境都触发 git 检查。
