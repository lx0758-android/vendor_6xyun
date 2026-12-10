# Codec2 服务 seccomp 策略

`android.hardware.media.c2-extended-seccomp_policy` 是本项目给
`vendor.media.c2-6xyun` 服务追加的策略，编译时与 AOSP 的
`android.hardware.media.c2-default-arm64.policy` 拼接后交给 minijail
（见 `frameworks/av/media/module/minijail/minijail.cpp`）。

## 为什么需要追加

默认策略面向“纯 Binder 转发的 Codec2 服务”。本项目把 V4L2 编解码、
libchrome 消息泵、cros-codecs（Rust）都放进了这个服务，因此多出一批系统调用。
策略里每一项都带注释说明调用来源，补之前先确认调用点。

当前已覆盖：

- V4L2 设备：`eventfd2`；
- libchrome 消息泵：`timerfd_*`、`epoll_*`；
- 解码（cros-codecs/v4l2r/Rust std）：`rseq`、`membarrier`、`statx`、`readv`、
  `sched_getaffinity`、`clone3`、`getcpu` 等；
- 参照软解 `mediaswcodec-arm64.policy` 相对默认策略额外多出的
  `fsetxattr`、`sendmsg`、`setsockopt`。

## SIGSYS 出现时怎么补

现象：`init: Service 'vendor.media.c2-6xyun' ... received SIGSYS`，服务被杀，
播放器报“无法播放此视频”。

1. 复现并抓日志。首选 minijail 的 SIGSYS handler（服务启动时会出现
   `libminijail: logging seccomp filter failures`，说明 `-L` 已开启），
   触发时会直接打印 syscall 名：
   ```sh
   logcat -d | grep -iE 'blocked syscall|libminijail|seccomp' | tail -40
   ```
   典型一行：
   ```text
   libminijail: blocked syscall: mseal
   # 或只有编号时：
   libminijail: blocked syscall: 462
   ```
   备选是内核审计日志（需 root）：
   ```sh
   dmesg | grep -i 'type=1326'
   ```
   ```text
   audit: type=1326 audit(0.0:123): ... comm="vendor.media.c2" ...
     syscall=NN ... sig=31 ... arch=c00000b7
   ```
   `arch` 为 `c00000b7` 表示 arm64。
2. 把 `syscall=NN` 换算成调用名。可用本机工具（同版本内核/头文件）：
   ```sh
   # 例如 syscall=62 -> write
   grep -RE '^[0-9]+[[:space:]]+arm64[[:space:]]' \
     bionic/libc/kernel/uapi/asm-generic/unistd.h 2>/dev/null
   ```
   或交叉对照 `bionic/libc/SYSCALLS.TXT`（arm64 部分）。
3. 只在确认调用来源后，按 `名字: 1` 追加到本策略文件末尾，并注明来源
   文件/函数（参考文件里现有注释）。
4. 重新编译并刷入：
   ```sh
   m android.hardware.media.c2-service-6xyun
   m vendorimage
   ```
5. 回归：重复触发路径，确认 `dmesg` 不再出现新的 `type=1326`，且服务不被杀。

## 注意

- 不要为了“省事”整表放开；每加一项都要有对应调用点。
- 追加策略只对 `vendor.media.c2-6xyun` 生效，不影响软解 `mediaswcodec`。
- 如果一条 audit 里同时报多个 syscall，先补第一个，再复现看下一个；内核每次
  只杀在第一个越界调用上。
- 以下是**无关噪声**，不要当成根因：
  - `compile_file: <fd>(75): syscall munmap redefined here` /
    `<fd>(39): previous definition here`：AOSP 的 default 策略里 `munmap`
    本来就有两行（第 39、75 行），minijail 拼接后重复只是 warning。
  - `failed to get path of fd 3: No such file or directory`：策略是通过 pipe
    fd 传入 minijail 的，pipe 没有路径，解析 `/proc/self/fd/3` 失败属正常。
