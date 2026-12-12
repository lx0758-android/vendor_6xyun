#!/usr/bin/env python3
"""在用户指定的 Docker 容器里执行一条命令，只返回退出码。

这是通用“容器执行媒介”，不包含任何构建知识：
- 输入：容器名、工作目录、命令、日志路径（均为显式参数）
- 输出：只打印 `exit=<code>`，不返回命令输出
- 命令的 stdout/stderr 全部写入日志文件，由调用方自行查看

路径约定：`--workdir` 和 `--log` 都是**主机路径**，脚本通过 `docker inspect`
的 bind mount 自动换算成容器内路径，因此日志在主机上可直接读取。
"""
from __future__ import annotations

import argparse
import fcntl
import json
import os
import pty
import select
import shutil
import struct
import subprocess
import sys
import termios
import time

MARKER = "DOCKER_EXEC_EXIT="
DEFAULT_TIMEOUT = 3 * 3600


def docker(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["docker", *args], capture_output=True, text=True)


def mounts_of(container: str) -> list[dict]:
    out = docker("inspect", "-f", "{{json .Mounts}}", container)
    try:
        return json.loads(out.stdout) or []
    except json.JSONDecodeError:
        return []


def map_path(container: str, host_path: str) -> str | None:
    """把主机路径换算成容器内路径；不在任何 bind mount 内时返回 None。"""
    host_path = os.path.abspath(host_path)
    best = None
    for m in mounts_of(container):
        if m.get("Type") != "bind" or not m.get("Source") or not m.get("Destination"):
            continue
        src = os.path.abspath(m["Source"])
        if host_path == src or host_path.startswith(src + os.sep):
            if best is None or len(src) > len(best[0]):
                best = (src, m["Destination"])
    if best is None:
        return None
    rel = os.path.relpath(host_path, best[0])
    return os.path.normpath(os.path.join(best[1], rel))


def pty_size(container: str) -> tuple[int, int]:
    """读取容器 shell 当前 tty 尺寸，attach 时保持不变。"""
    out = docker("top", container, "-o", "pid,tty,cmd")
    for line in out.stdout.splitlines()[1:]:
        parts = line.split(None, 2)
        if len(parts) < 3:
            continue
        pid, tty = parts[0], parts[1]
        if not tty.startswith("pts/") or "bash" not in parts[2]:
            continue
        sz = subprocess.run(
            ["stty", "-F", f"/proc/{pid}/root/dev/{tty}", "size"], capture_output=True, text=True
        )
        m = sz.stdout.strip().split()
        if len(m) == 2 and m[0].isdigit() and m[1].isdigit():
            rows, cols = int(m[0]), int(m[1])
            if rows > 2 and cols > 20:
                return rows, cols
    return 50, 200


def exit_code_from_log(log: str) -> int | None:
    try:
        with open(log, encoding="utf-8", errors="ignore") as f:
            for line in f:
                if line.startswith(MARKER):
                    try:
                        return int(line.split("=", 1)[1].split()[0])
                    except (IndexError, ValueError):
                        return 1
    except FileNotFoundError:
        return None
    return None


def shell_quote(value: str) -> str:
    return "'" + value.replace("'", "'\\''") + "'"


def main() -> int:
    p = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    p.add_argument("--container", default=os.environ.get("BUILD_CONTAINER"),
                   help="目标容器名（或 BUILD_CONTAINER）")
    p.add_argument("--workdir", required=True, help="工作目录（主机路径）")
    p.add_argument("--cmd", required=True, help="要执行的 shell 命令")
    p.add_argument("--log", required=True, help="命令输出日志（主机路径）")
    p.add_argument("--env", action="append", default=[], metavar="K=V",
                   help="注入环境变量，可重复")
    p.add_argument("--timeout", type=int,
                   default=int(os.environ.get("DOCKER_EXEC_TIMEOUT", DEFAULT_TIMEOUT)),
                   help="等待命令结束的超时秒数")
    p.add_argument("--dry-run", action="store_true", help="只打印容器内脚本，不执行")
    args = p.parse_args()

    if not shutil.which("docker"):
        sys.exit("找不到 docker")
    if not args.container:
        sys.exit("必须用 --container 指定容器（或设置 BUILD_CONTAINER）")
    running = docker("inspect", "-f", "{{.State.Running}}", args.container)
    if running.returncode != 0 or running.stdout.strip() != "true":
        sys.exit(f"容器未运行：{args.container}")

    workdir_host = os.path.abspath(args.workdir)
    log_host = os.path.abspath(args.log)
    c_workdir = map_path(args.container, workdir_host)
    c_log = map_path(args.container, log_host)
    if not c_workdir:
        sys.exit(f"容器 {args.container} 没有 bind mount 覆盖工作目录：{workdir_host}")
    if not c_log:
        sys.exit(f"容器 {args.container} 没有 bind mount 覆盖日志路径：{log_host}")

    exports = "".join(f"export {e}\n" for e in args.env)
    script = f"""cd {shell_quote(c_workdir)} || {{ echo {MARKER}125 >> {shell_quote(c_log)}; exit 0; }}
{exports}mkdir -p {shell_quote(os.path.dirname(c_log))}
: > {shell_quote(c_log)}
{{ {args.cmd}; echo {MARKER}$?; }} >> {shell_quote(c_log)} 2>&1
"""

    if args.dry_run:
        print(script)
        return 0

    os.makedirs(os.path.dirname(log_host), exist_ok=True)
    open(log_host, "w").close()

    rows, cols = pty_size(args.container)
    pid, fd = pty.fork()
    if pid == 0:
        os.execvp("docker", ["docker", "attach", args.container])
        os._exit(127)
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    os.write(fd, script.encode())

    deadline = time.time() + args.timeout
    code: int | None = None
    fd_open = True
    try:
        while time.time() < deadline:
            if fd_open:
                r, _, _ = select.select([fd], [], [], 1.0)
                if r:
                    try:
                        if not os.read(fd, 65536):
                            fd_open = False
                    except OSError:
                        fd_open = False
            else:
                time.sleep(2)
            code = exit_code_from_log(log_host)
            if code is not None:
                break
        else:
            print("exit=124")
            return 124
    finally:
        try:
            os.close(fd)
        except OSError:
            pass
        try:
            os.waitpid(pid, 0)
        except ChildProcessError:
            pass

    code = 1 if code is None else code
    print(f"exit={code}")
    return code


if __name__ == "__main__":
    raise SystemExit(main())
