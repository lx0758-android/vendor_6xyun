"""重放 vendor/6xyun/source/patches/aosp 下的补丁。

`repo sync` 需使用 --force-checkout：它会把上次应用的补丁当作未提交修改
丢弃；补丁新建的未跟踪文件由本模块在重放前清理。
"""

import os
import subprocess
import sys

# 只处理 AOSP 仓库的补丁。kernel/ 下的补丁不参与 Android 构建。
AOSP_ROOT = os.path.join("vendor", "6xyun", "source", "patches", "aosp")


def root_dir():
    """返回 manifest 根目录，不依赖调用时的当前目录。"""
    here = os.path.dirname(os.path.abspath(__file__))  # vendor/6xyun/.hook
    return os.path.abspath(os.path.join(here, "..", "..", ".."))


def git(path, *args):
    return subprocess.run(
        ["git", "-C", path, *args], capture_output=True, text=True, check=False
    )


def new_files_in_patch(path):
    """返回补丁新建的文件（`--- /dev/null` 后紧跟的 `+++ b/<路径>`）。"""
    created = set()
    dev_null = False
    with open(path, encoding="utf-8", errors="ignore") as f:
        for line in f:
            if line.startswith("--- /dev/null"):
                dev_null = True
            elif line.startswith("+++ b/"):
                if dev_null:
                    created.add(line[len("+++ b/") :].rstrip("\n"))
                dev_null = False
            elif line.startswith("+++ "):
                dev_null = False
    return created


def apply_patch(checkout, repo, patch):
    """幂等应用单个补丁，返回是否成功。"""
    name = f"{repo}/{os.path.basename(patch)}"

    if git(checkout, "apply", "--reverse", "--check", patch).returncode == 0:
        print(f"[patch] already applied: {name}")
        return True

    # 补丁新建的文件会以未跟踪状态残留（git checkout -f 不删未跟踪文件），
    # 导致 git apply 因“文件已存在”失败。仅清理未被跟踪的同名文件。
    for f in sorted(new_files_in_patch(patch)):
        full = os.path.join(checkout, f)
        if not os.path.isfile(full):
            continue
        if git(checkout, "ls-files", "--error-unmatch", "--", f).returncode != 0:
            os.remove(full)
            print(f"[patch] removed stale file: {repo}/{f}")

    checked = git(checkout, "apply", "--check", patch)
    if checked.returncode != 0:
        print(f"[patch] FAILED: {name}", file=sys.stderr)
        if checked.stderr.strip():
            print(checked.stderr.strip(), file=sys.stderr)
        return False

    if git(checkout, "apply", patch).returncode != 0:
        print(f"[patch] FAILED: {name}", file=sys.stderr)
        return False
    print(f"[patch] applied: {name}")
    return True


def apply():
    """遍历并幂等应用所有 AOSP 补丁，返回是否全部成功。"""
    aosp_root = os.path.join(root_dir(), AOSP_ROOT)
    if not os.path.isdir(aosp_root):
        print("[patch] no aosp patches")
        return True

    patch_dirs = []
    for dirpath, _, names in os.walk(aosp_root):
        if any(n.endswith(".patch") for n in names):
            patch_dirs.append(dirpath)

    ok = True
    for patch_dir in sorted(patch_dirs):
        repo = os.path.relpath(patch_dir, aosp_root)
        checkout = os.path.join(root_dir(), repo)
        if not os.path.isdir(os.path.join(checkout, ".git")):
            print(f"[patch] skip {repo}: no git checkout")
            continue

        patches = [
            os.path.join(patch_dir, n)
            for n in sorted(os.listdir(patch_dir))
            if n.endswith(".patch")
        ]
        for patch in patches:
            if not apply_patch(checkout, repo, patch):
                return False
    return ok


if __name__ == "__main__":
    sys.exit(0 if apply() else 1)