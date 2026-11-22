import os
import re
import subprocess

# 只处理 AOSP 仓库的补丁。kernel/ 下的补丁不参与 Android 构建，
# 也不需要在 repo sync 前还原。
AOSP_ROOT = os.path.join("vendor", "6xyun", "patches", "aosp")


def patch_files(patch_dir):
    """解析目录内所有补丁，返回（涉及的文件，补丁新建的文件）。"""
    files = set()
    created = set()
    for name in os.listdir(patch_dir):
        if not name.endswith(".patch"):
            continue
        with open(os.path.join(patch_dir, name), encoding="utf-8", errors="ignore") as f:
            prev = None
            for line in f:
                m = re.match(r"^diff --git a/\S+ b/(\S+)", line)
                if m:
                    files.add(m.group(1))
                m = re.match(r"^\+\+\+ b/(\S+)", line)
                if m and prev is not None and prev.startswith("--- /dev/null"):
                    created.add(m.group(1))
                prev = line
    return files, created


def main(*args, **kwargs):
    root = os.getcwd()
    aosp_root = os.path.join(root, AOSP_ROOT)
    if not os.path.isdir(aosp_root):
        print("[pre-sync] no aosp patches")
        return True

    for dirpath, _, names in os.walk(aosp_root):
        if not any(n.endswith(".patch") for n in names):
            continue

        repo = os.path.relpath(dirpath, aosp_root)
        path = os.path.join(root, repo)
        if not os.path.isdir(os.path.join(path, ".git")):
            print(f"[pre-sync] skip {repo}: no git checkout")
            continue

        files, created = patch_files(dirpath)
        if not files:
            print(f"[pre-sync] no patch files for {repo}")
            continue

        # 补丁新建的文件不在 git 的跟踪范围内，checkout 不会删除它们，
        # 再次应用补丁时会因为文件已存在而失败，所以先显式清理。
        removed = 0
        for name in sorted(created):
            full = os.path.join(path, name)
            if os.path.isfile(full):
                os.remove(full)
                removed += 1
        if removed:
            print(f"[pre-sync] removed {removed} generated file(s) in {repo}")

        # 只对已跟踪的文件执行 checkout，新建文件已在上一步删除。
        tracked = sorted(files - created)
        if not tracked:
            print(f"[pre-sync] clean: {repo}")
            continue

        dirty = subprocess.run(
            ["git", "-C", path, "status", "--porcelain", "--"] + tracked,
            capture_output=True, text=True, check=False)
        if dirty.returncode != 0 or not dirty.stdout.strip():
            print(f"[pre-sync] clean: {repo}")
            continue

        subprocess.run(["git", "-C", path, "checkout", "--"] + tracked, check=False)
        print(f"[pre-sync] reverted {len(tracked)} file(s) in {repo}")
    return True


if __name__ == "__main__":
    main()
