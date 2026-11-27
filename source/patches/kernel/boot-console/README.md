# kernel/boot-console

内核启动期控制台（`drm_log`）相关补丁。

## 来源

- 仓库：`kernel-6.18/common`（AOSP 官方内核 + 设备补丁）
- 上游文件：`drivers/gpu/drm/clients/drm_log.c`、`drivers/gpu/drm/panel/panel-raspberrypi-touchscreen.c`
- 使能方式：GKI 内建 `rockchipdrm` 显示栈 + `CONFIG_DRM_CLIENT_LOG=y`，内核命令行 `console=drm_log`

## 补丁

| 序号 | 文件 | 内容 |
| --- | --- | --- |
| 0001 | `0001-drm-log-batch-flush.patch` | 去掉默认的逐行/周期性 dirtyfb 提交（`drm_client_lib.flush_interval_ms`，默认 0），让显示控制器持续扫描最新内容；补齐静默失败路径日志 |
| 0002 | `0002-panel-rpi-touchscreen-add-panel-before-dsi.patch` | 把 `drm_panel_add()` 提到 DSI 设备创建之前，并让 DSI client 在 attach 前回填 `ts->dsi`，消除首次 `-EPROBE_DEFER` 造成的约 0.3s 延迟 |

## 现象与原因

`drm_log` 每画一行就 `drm_client_framebuffer_flush()` 一次；而 rockchipdrm 的
framebuffer `dirty` 是 `drm_atomic_helper_dirtyfb`，每次 flush 都会触发一次阻塞式
atomic commit，`commit tail` 走 `drm_atomic_helper_commit_tail_rpm`，并在
`drm_atomic_helper_wait_for_vblanks()` 中至少等一个 vblank（60Hz 下约 16ms）。

一次行输出包含“清下一行 + 写当前行”两次 flush，因此控制台吞吐只有约 30 行/秒，
而启动日志峰值可达上百行/秒。表现为：

- 屏幕上的日志不是顺畅滚动，而是一条黑色擦除带非常缓慢地往下走；
- `rockchipdrm` 接管后重新注册 console 会回放整个 log buffer，回放需要十几秒。

## 修复

关键结论：**dirtyfb 并不影响内容能不能显示**。VOP 一直扫描同一块 framebuffer，
CPU 写进 WC 映射的内存在下一帧就能被取到；`dirty` 只是给驱动的 damage 提示。
所以周期性提交完全可以去掉，让显示控制器按自己的刷新率取最新内容。

- 每行只把 damage 合并进 `scanout->dirty`；
- `drm_log_write_thread()` 里按 `drm_client_lib.flush_interval_ms` 决定是否提交：
  - **默认 0：从不提交**，滚动跟随显示刷新率，写入线程也不再空等 vblank；
  - `>0`：每 N 毫秒统一提交一次，给需要显式 damage 通知的驱动用（例如带
    PSR/自刷新、必须被唤醒的面板）；
- `drm_log_write_thread()` 进入前即持有 `device_lock`（`drm_log_lock()`），
  `dirty` 状态无需额外加锁；
- 补齐静默失败路径的日志：modeset 探测失败、找不到 modeset、初始提交失败、
  没有可用 scanout、flush 返回错误时都会记录原因（写入路径不能直接 printk，
  否则会递归回本 console），在 console 注册后/注销时统一打印。上游这些分支全部
  静默返回，一旦屏幕上没有内容就无法区分“没画”和“画了但显示链路不通”。

代价是没有 vblank 同步，滚动时可能有轻微撕裂；与 fbcon 直接写帧缓冲的行为一致。
需要绝对无撕裂就得做双缓冲 + 非阻塞 flip，改动远大于收益。

## 面板 probe 顺序造成的 0.3s 延迟

`mipi_dsi_device_register_full()` 不是单纯地创建设备：它在 `device_add()` 里
**同步** probe 新建的 DSI client。`dw_mipi_dsi_host_attach()` 又会通过
`devm_drm_of_get_bridge()` 在 DRM panel 注册表里查找这块面板，用来建立
panel bridge。而驱动原来把 `drm_panel_add()` 放在 `register_full()` 之后，
于是第一次 attach 必然失败：

```
rpi-ts-dsi fe070000.dsi.0: failed to attach dsi to host: -517
```

`-EPROBE_DEFER` 的设备不会马上重试：`driver_deferred_probe_enable` 要等到
`deferred_probe_initcall()`（`late_initcall`）才置位，见
`drivers/base/dd.c` 里的 `deferred_probe_initcall()`。所以这一失败要等到整个
initcall 阶段结束（实测 0.86s → 1.17s）才被重试，屏幕也就晚了约 0.3s。

补丁 0002 做两件事：

- 把 `drm_panel_add()` 提到 `mipi_dsi_device_register_full()` 之前，让第一次
  attach 就能在注册表里找到面板；
- 在 `rpi_touchscreen_dsi_probe()` 里于 `mipi_dsi_attach()` 之前把
  `mipi_dsi_device` 回填给面板驱动。因为 attach 会在 DSI client probe 内同步
  触发 component bind 并注册 `drm_log` console，随后 printk 的 nbcon 线程
  可能立即做首次 modeset 并回调面板的 `prepare/enable`，此时 `ts->dsi` 必须
  已经有效。

不修 `drivers/base/dd.c`：把 deferred probe 整体提前会改变全系统的 probe 时机，
影响面远大于这 0.3s。

## 为什么不做 U-Boot 帧缓冲交接

早期版本曾让 U-Boot 保留已点亮帧缓冲、通过 `simple-framebuffer` 交给内核，
由 `simpledrm` + `drm_log` 在 0.8s 起画日志，实测可以显示 671 条记录，但交给
`rockchipdrm` 时不可靠：

- `vop_mmu`/`dsi` 与 VOP 同处 `PD_VO`，Rockchip 的 PM 域胶水层会在设备运行时
  挂起时关掉共用的 `ACLK_VOP`/`HCLK_VOP`/`PCLK_DSITX_1`，并在域内最后一个设备
  挂起时把整个域断电；
- 即使内核在交接时清掉 bootloader 遗留的窗口，`rockchipdrm` 首次 modeset 仍会
  每帧报 `POST_BUF_EMPTY irq err at vp1`，画面只剩纯色并最终拖死系统；
  U-Boot 的 `rk3568_vop_remove()` 注释也写明 “window plane enabled causes VOP
  IOMMU to fail”。

因此改为把 `rockchipdrm` 显示栈内建到 GKI vmlinux，让内核从复位状态初始化显示，
日志从约 1s 起直接由 `rockchipdrm` 的 `drm_log` 客户端输出。U-Boot 保持默认
`CONFIG_VIDEO_REMOVE=y`（跳转前关闭自己的窗口）。

## 应用

`kernel/` 下的补丁不参与 Android 构建，由维护者在内核仓库按序手动应用：

```bash
cd <kernel>/common
git apply /path/to/0001-drm-log-batch-flush.patch
git apply /path/to/0002-panel-rpi-touchscreen-add-panel-before-dsi.patch
```

当工作树与这两个补丁一致时，`git apply --reverse --check` 应通过：

```bash
git -C <kernel>/common apply --reverse --check \
  /path/to/0001-drm-log-batch-flush.patch
git -C <kernel>/common apply --reverse --check \
  /path/to/0002-panel-rpi-touchscreen-add-panel-before-dsi.patch
```

## 回退

- 回退 0001：`drm_log` 恢复逐行提交，日志仍可显示，只是启动阶段刷新缓慢。
- 回退 0002：显示仍然可用，但会退回“首次 attach `-EPROBE_DEFER`、等 late_initcall
  重试”的路径，屏幕大约晚 0.3s 亮起。