---
name: docker-build
description: 在用户指定的 Docker 容器里执行任意命令，输入是容器名、工作目录、命令、日志路径，输出只有退出码。当需要进入共享容器运行编译、脚本或长命令（本机不直接执行）时使用。不绑定具体构建系统。关键词：docker attach、容器执行、编译、构建、m vendorimage、bazel、内核、长命令、日志。
---

# Docker 容器执行器

这是一个**通用媒介**：进入用户指定的容器，在指定工作目录执行一条命令，把输出写进
指定日志，只返回退出码。脚本里没有任何构建系统的知识（不知道 `m`、`bazel`、`lunch`）。

## 约束

- 只通过 `docker attach` 注入命令，**禁止 `docker exec`**。
- 不做设备操作（`adb` / `fastboot` / `scp` 等）。
- 不猜测容器、目录或命令：三项都由调用方显式给出。

## 上下文控制（必须遵守）

构建和长命令很容易把上下文塞满，必须遵守以下规则：

- **输出落盘，不要回显到对话**：命令的输出只写入 `--log` 日志，禁止在对话中
  `cat` 整个构建日志或把大段 stdout/stderr 原样返回。
- **只读摘要**：成功时最多读取日志最后几行确认构建成功/失败标记；失败时只
  提取 `FAILED:`、`error:`、`Error:` 等错误附近少量关键行，例如：
  ```bash
  tail -n 40 out/agent-build.log
  grep -nE 'FAILED:|error:|Error [0-9]' out/agent-build.log | tail -n 30
  ```
  不要把完整编译日志、数千行 `warning` 或命令回显带回上下文。
- **最小目标与增量优先**：只改 HAL/产品配置时用 `vendorbootimage`、`vendorimage`、
  `superimage` 等最小目标；只有明确需要时才执行全量 `make`。避免习惯性 `-j$(nproc)`
  全量构建，资源受限时按用户指定线程数（如 `-j28`）。
- **等待通知，不轮询**：长构建放后台执行，依赖完成通知；不要反复 `tail`/`ps` 轮询
  进度，也不要重复读取同一份日志。
- **搜索必须限范围并截断**：禁止在 AOSP/内核根目录无差别 `rg`/`find`；先限定到
  相关目录或模块路径，并配合 `head`/`tail` 或明确行数上限，避免把海量匹配刷进上下文。
- **大对象进临时文件**：长日志、反汇编、完整源码转储先写临时文件，只把结论和必要的
  几行证据带回对话。

## 输入 / 输出契约

```bash
.agents/skills/docker-build/scripts/run.sh \
  --container <容器名> \
  --workdir <主机路径> \
  --cmd '<shell 命令>' \
  --log <主机路径>
```

| 参数 | 含义 |
| --- | --- |
| `--container` | 目标容器（或环境变量 `BUILD_CONTAINER`），必须已在运行 |
| `--workdir` | 工作目录，主机路径；用 `docker inspect` 的 bind mount 换算成容器内路径 |
| `--cmd` | 要执行的 shell 命令，原样交给容器 shell |
| `--log` | 命令 stdout/stderr 的落盘位置，主机路径（bind mount 内），默认覆盖写 |
| `--env K=V` | 注入环境变量，可重复 |
| `--timeout` | 超时秒数（默认 3 小时，或 `DOCKER_EXEC_TIMEOUT`） |
| `--dry-run` | 只打印会注入容器的脚本 |

输出只有一行：

```text
exit=0
```

- 成功：`exit=0`
- 命令非 0：`exit=<命令返回码>`
- 超时：`exit=124`（不发信号，容器内命令继续跑，日志仍可查看）
- 工作目录不存在：`exit=125`

**命令输出不返回给调用方**，需要时直接读 `--log` 指定的文件。

## 示例

AOSP vendor 镜像（`lunch` 属于命令的一部分，由调用方决定）：

```bash
scripts/run.sh --container <容器> \
  --workdir ~/projects/android/android_17 \
  --cmd 'if [ -z "$TARGET_PRODUCT" ]; then source build/envsetup.sh && lunch <product> <variant>; fi; m vendorimage -j$(nproc)' \
  --log ~/projects/android/android_17/out/agent-build.log
```

```bash
scripts/run.sh --container <容器> \
  --workdir ~/projects/android/android_lineage_24.0 \
  --cmd 'if [ -z "$TARGET_PRODUCT" ]; then source build/envsetup.sh && lunch <product> <variant>; fi; m vendorimage -j$(nproc)' \
  --log ~/projects/android/android_lineage_24.0/out/agent-build.log
```

内核构建（Bazel/Kleaf）：

```bash
scripts/run.sh --container <容器> \
  --workdir ~/projects/android/kernel_android-17-6.18 \
  --cmd 'tools/bazel run --config=fast --jobs=$(nproc) --keep_going --make_jobs=$(nproc) --make_keep_going //common:orangepi3b_dist' \
  --log ~/projects/android/kernel_android-17-6.18/out/agent-kernel.log
```

任意命令：

```bash
scripts/run.sh --container <容器> --workdir ~/projects/x --cmd 'ninja -C build' --log /tmp/ninja.log
```

## 实现与坑

- attach 前读取容器 shell 当前 PTY 尺寸（`docker top` 找 `bash` 的 `pts/*`，再
  `stty -F /proc/<pid>/root/dev/<tty> size`），避免把用户终端改成 1×1。
- 命令输出**必须**重定向到 bind mount 上的日志：直接打到 TTY 时若无读端，管道写满会
  表现为“卡住”。
- 完成标记：脚本在日志末尾写 `DOCKER_EXEC_EXIT=<code>`，主机侧轮询该标记判断结束；
  attach 客户端提前断开不影响容器内命令继续执行。
- 构建前清空日志由脚本完成（`: > log`），避免读到上一次的退出码。
- 同一个容器 shell 上**不要并发注入两条长命令**。
- 长任务建议由调用方后台执行；脚本会阻塞到出现退出标记。
- `lunch`、环境变量、`source` 等环境准备都写在 `--cmd` 里，脚本不替调用方做。

## 本项目实际工作流（参考）

> 下面容器名、目录按当前机器填写；换机器时按 `docker ps` / bind mount 调整。

### 内核（容器 `kernel`）

```bash
scripts/run.sh --container kernel \
  --workdir ~/projects/android/kernel_android-17-6.18 \
  --cmd 'tools/bazel run --config=fast --jobs=$(nproc) --keep_going --make_jobs=$(nproc) --make_keep_going //common:orangepi3b_dist' \
  --log ~/projects/android/kernel_android-17-6.18/out/agent-kernel.log
```

- 内核改动用 `//common:orangepi3b_dist` 出 `out/orangepi3b/dist/`（含 `.ko`）。
- 失败先看日志尾部 `error:` / `Error 2` / `modpost`；KMI 缺符号时补
  `common/gki/aarch64/symbols/6xyun` 后重跑。

### AOSP（容器 `android`）

```bash
scripts/run.sh --container android \
  --workdir ~/projects/android/android_17 \
  --cmd 'source build/envsetup.sh && lunch orangepi_3b cp2a userdebug && make -j14 bootimage vendorbootimage vendorimage' \
  --log ~/projects/android/android_17/out/agent-build.log
```

- **Android 依赖内核产物，必须串行**：先拿到 kernel `exit=0`，再跑 AOSP；不要两个容器并行。
- 只改 HAL/产品配置时通常 `make -j14 vendorimage` 即可；改了内核/模块或
  `BOARD_KERNEL_CMDLINE`（例如 `cma=`）必须重建 `bootimage`/`vendorbootimage`。
- 失败先看日志尾部 `FAILED:`、`error:`；`-Werror` 常见（sign-compare、format）；
  改完重跑同一命令即可增量构建。
- 日志固定放 `out/agent-*.log`，便于事后 `grep`/`tail`；不要在容器 TTY 直接看长输出。

