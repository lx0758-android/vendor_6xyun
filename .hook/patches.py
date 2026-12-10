"""重放 vendor/6xyun/source/patches/aosp 下的补丁。

`repo sync` 需使用 --force-checkout：它会把上次应用的补丁当作未提交修改
丢弃；补丁新建的未跟踪文件由本模块在重放前清理。
"""

import os
import subprocess
import sys
import tempfile

# 只处理 AOSP 仓库的补丁。kernel/ 下的补丁不参与 Android 构建。
AOSP_ROOT = os.path.join("vendor", "6xyun", "source", "patches", "aosp")


def root_dir():
    """返回 manifest 根目录，不依赖调用时的当前目录。"""
    here = os.path.dirname(os.path.abspath(__file__))  # vendor/6xyun/.hook
    return os.path.abspath(os.path.join(here, "..", "..", ".."))


def git(path, *args, env=None):
    return subprocess.run(
        ["git", "-C", path, *args],
        capture_output=True,
        text=True,
        check=False,
        env=env,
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


def applied_in_temp_index(checkout, patches):
    """用临时 index 判断整栈补丁哪些已经应用。

    单个补丁的 `git apply --reverse --check` 只看最终工作区。多个补丁修改
    同一文件时，后一个补丁会改变前一个补丁的上下文，导致前一个补丁明明
    已应用却 reverse-check 失败、forward-check 也失败（既不能反打，也不能
    正打）。这里把当前工作区写进一个临时 index，再从最后一个补丁开始逐个
    反向应用：能反向的就是已应用，能正向的就是未应用。整个过程只改临时
    index，不碰工作区，也不会刷新文件时间。

    返回 (ok, applied, error)，applied[i] 表示 patches[i] 已应用。
    """
    index_fd, index_path = tempfile.mkstemp(prefix="6xyun-patches-")
    os.close(index_fd)
    env = dict(os.environ, GIT_INDEX_FILE=index_path)

    try:
        result = git(checkout, "read-tree", "HEAD", env=env)
        if result.returncode != 0:
            return False, None, result.stderr.strip()

        # 把补丁涉及的文件按工作区当前内容写入临时 index。
        paths = set()
        for patch in patches:
            result = git(checkout, "apply", "--numstat", patch)
            if result.returncode != 0:
                return False, None, result.stderr.strip()
            for line in result.stdout.splitlines():
                parts = line.split("\t")
                if len(parts) >= 3 and parts[2]:
                    paths.add(parts[2])

        if paths:
            result = git(checkout, "add", "-A", "--", *sorted(paths), env=env)
            if result.returncode != 0:
                return False, None, result.stderr.strip()

        applied = [False] * len(patches)
        for i in range(len(patches) - 1, -1, -1):
            patch = patches[i]
            if git(
                checkout, "apply", "--cached", "--reverse", "--check", patch, env=env
            ).returncode == 0:
                result = git(
                    checkout, "apply", "--cached", "--reverse", patch, env=env
                )
                if result.returncode != 0:
                    return False, None, result.stderr.strip()
                applied[i] = True
            elif git(
                checkout, "apply", "--cached", "--check", patch, env=env
            ).returncode == 0:
                applied[i] = False
            else:
                result = git(
                    checkout, "apply", "--cached", "--reverse", "--check", patch, env=env
                )
                return False, None, result.stderr.strip()

        return True, applied, None
    finally:
        try:
            os.unlink(index_path)
        except OSError:
            pass


def apply_repo(checkout, repo, patches):
    """幂等应用一个仓库的补丁，返回是否成功。"""
    states = []
    for patch in patches:
        reverse_ok = (
            git(checkout, "apply", "--reverse", "--check", patch).returncode == 0
        )
        forward_ok = git(checkout, "apply", "--check", patch).returncode == 0
        states.append((reverse_ok, forward_ok))

    # 常见路径：全部已应用 / 全部未应用，不需要临时 index。
    if all(reverse_ok for reverse_ok, _ in states):
        for patch in patches:
            print(f"[patch] already applied: {repo}/{os.path.basename(patch)}")
        return True
    if all(forward_ok for _, forward_ok in states):
        for patch in patches:
            if not apply_patch(checkout, repo, patch):
                return False
        return True

    # 混合状态，或某个补丁因为后续补丁改变上下文而两种检查都失败：
    # 用临时 index 还原出“整栈已应用/未应用”的真实状态。
    ok, applied, error = applied_in_temp_index(checkout, patches)
    if not ok:
        print(f"[patch] FAILED: {repo}: {error}", file=sys.stderr)
        return False

    for patch, is_applied in zip(patches, applied):
        name = f"{repo}/{os.path.basename(patch)}"
        if is_applied:
            print(f"[patch] already applied: {name}")
        elif not apply_patch(checkout, repo, patch):
            return False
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
        if not apply_repo(checkout, repo, patches):
            return False
    return ok


if __name__ == "__main__":
    sys.exit(0 if apply() else 1)