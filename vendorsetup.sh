#!/bin/bash
# 由 build/envsetup.sh source。确保 device/6xyun 下的本地补丁已应用，
# 这样 external/v4l2_codec2 可以保持上游干净状态。
"$(dirname "${BASH_SOURCE[0]}")/apply-patches.sh" || \
    echo "warning: device/6xyun 的本地补丁未能应用" >&2
