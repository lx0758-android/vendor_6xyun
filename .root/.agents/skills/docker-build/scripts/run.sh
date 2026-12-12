#!/bin/bash
# 兼容入口：参数原样透传给 run.py。
exec python3 "$(dirname "$0")/run.py" "$@"
