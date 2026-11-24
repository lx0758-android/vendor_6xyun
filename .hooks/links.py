"""维护设备目录下的软链接。"""

import os
import subprocess
import sys

# 目标相对 manifest 根目录
LINKS = [
    ("u-boot", "../../bootloader/u-boot"),
    ("kernel-6.18", "../kernel_android-17-6.18"),
]


def root_dir():
    """返回 manifest 根目录，不依赖调用时的当前目录。"""
    here = os.path.dirname(os.path.abspath(__file__))  # device/6xyun/.hooks
    return os.path.abspath(os.path.join(here, "..", "..", ".."))


def create():
    """在 manifest 根目录下创建 LINKS 描述的软链接，返回是否全部成功。"""
    root = root_dir()
    for name, target in LINKS:
        link = os.path.join(root, name)
        if not os.path.isdir(os.path.join(root, target)):
            print(f"[post-sync] skip {name}: target not found -> {target}")
            continue
        # -s 软链 / -f 覆盖 / -n 已是指向目录的链接时替换而非跟进
        subprocess.run(["ln", "-sfn", target, link], check=True)
        print(f"[post-sync] {name} -> {target}")
    return True


if __name__ == "__main__":
    sys.exit(0 if create() else 1)