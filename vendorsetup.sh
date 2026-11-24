#!/bin/bash
# 由 build/envsetup.sh source。确保 device/6xyun 下的本地补丁已应用，
# 这样 external 下的上游仓库可以保持干净状态。
python3 "$(dirname "${BASH_SOURCE[0]}")/.hooks/patches.py" || \
    echo "warning: device/6xyun 的本地补丁未能应用" >&2