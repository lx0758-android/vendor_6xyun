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


def patch_paths(checkout, patches):
    """收集补丁栈涉及的文件路径，返回 (paths, error)。"""
    paths = set()
    for patch in patches:
        result = git(checkout, "apply", "--numstat", patch)
        if result.returncode != 0:
            return None, result.stderr.strip()
        for line in result.stdout.splitlines():
            parts = line.split("\t")
            if len(parts) >= 3 and parts[2]:
                paths.add(parts[2])
    return paths, None


def stage_worktree_to_index(checkout, paths, env):
    """把工作区中补丁涉及的路径写入临时 index，返回错误信息或 None。"""
    for path in sorted(paths):
        full = os.path.join(checkout, path)
        if os.path.lexists(full):
            result = git(checkout, "add", "-A", "--", path, env=env)
            if result.returncode != 0:
                return result.stderr.strip()
            continue
        tracked = git(checkout, "ls-files", "--error-unmatch", "--", path, env=env)
        if tracked.returncode == 0:
            result = git(
                checkout, "update-index", "--force-remove", "--", path, env=env
            )
            if result.returncode != 0:
                return result.stderr.strip()
    return None


def applied_in_temp_index(checkout, patches):
    """用临时 index 判断补丁栈是否为前缀已应用状态。

    补丁按序号构成一个栈，工作区只应处于“前 k 个已应用”的某个状态。
    这里分别构造两份临时 index：一份是工作区快照，另一份从 HEAD 开始
    按序正向应用补丁；每一步比较 tree，命中即得到已应用的前缀长度。
    整个过程只写临时 index，不碰工作区，也不会刷新文件时间。

    返回 (ok, applied, error)，applied[i] 表示 patches[i] 已应用。
    """
    paths, error = patch_paths(checkout, patches)
    if paths is None:
        return False, None, error

    actual_fd, actual_path = tempfile.mkstemp(prefix="6xyun-patches-actual-")
    os.close(actual_fd)
    sim_fd, sim_path = tempfile.mkstemp(prefix="6xyun-patches-sim-")
    os.close(sim_fd)
    actual_env = dict(os.environ, GIT_INDEX_FILE=actual_path)
    sim_env = dict(os.environ, GIT_INDEX_FILE=sim_path)
    try:
        result = git(checkout, "read-tree", "HEAD", env=actual_env)
        if result.returncode != 0:
            return False, None, result.stderr.strip()
        error = stage_worktree_to_index(checkout, paths, actual_env)
        if error:
            return False, None, error
        result = git(checkout, "write-tree", env=actual_env)
        if result.returncode != 0:
            return False, None, result.stderr.strip()
        actual_tree = result.stdout.strip()

        result = git(checkout, "read-tree", "HEAD", env=sim_env)
        if result.returncode != 0:
            return False, None, result.stderr.strip()
        for i, patch in enumerate(patches):
            result = git(checkout, "write-tree", env=sim_env)
            if result.returncode != 0:
                return False, None, result.stderr.strip()
            if result.stdout.strip() == actual_tree:
                applied = [True] * i + [False] * (len(patches) - i)
                return True, applied, None
            result = git(
                checkout, "apply", "--cached", patch, env=sim_env
            )
            if result.returncode != 0:
                return False, None, result.stderr.strip()

        result = git(checkout, "write-tree", env=sim_env)
        if result.returncode != 0:
            return False, None, result.stderr.strip()
        if result.stdout.strip() == actual_tree:
            return True, [True] * len(patches), None
        return False, None, "工作区状态与补丁栈不匹配"
    finally:
        for path in (actual_path, sim_path):
            try:
                os.unlink(path)
            except OSError:
                pass


def clean_stale_created_files(checkout, repo, patches):
    """清理补丁新建但未被跟踪的残留文件，返回是否清理过。"""
    removed = False
    for patch in patches:
        for f in sorted(new_files_in_patch(patch)):
            full = os.path.join(checkout, f)
            if not os.path.isfile(full):
                continue
            if git(checkout, "ls-files", "--error-unmatch", "--", f).returncode != 0:
                os.remove(full)
                print(f"[patch] removed stale file: {repo}/{f}")
                removed = True
    return removed


def apply_repo(checkout, repo, patches):
    """幂等应用一个仓库的补丁，返回是否成功。"""
    ok, applied, error = applied_in_temp_index(checkout, patches)
    if not ok and clean_stale_created_files(checkout, repo, patches):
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