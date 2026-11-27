# Proposal

## Why

当前内核关闭了 `VT`/`FB`/`FB_CONSOLE`，内核态没有任何向屏幕输出的能力。U-Boot 把显示交给内核后，屏幕会一直无输出，直到 Android 拉起源码加载显示驱动（约 3.2s）并渲染开机动画；启动过程只能依赖串口观察。

本变更要在**内核早期**把 `printk` 控制台日志显示到屏幕上，缩短“看不到设备状态”的时间窗口，同时不引入 `fbcon`/虚拟终端、不提供交互终端。

早期曾尝试“U-Boot 保留已点亮帧缓冲 + simple-framebuffer 交接 + simpledrm”，实测可以做到 0.8s 出日志，但把 bootloader 配置过的 VOP/DSI 交给 `rockchipdrm` 时反复出现 `POST_BUF_EMPTY`、遗留平面 DMA 与 IOMMU 冲突，屏幕在 3s 左右黑掉甚至拖死系统。该路径已放弃。

## What Changes

- **显示栈内建到 GKI vmlinux**：`CONFIG_DRM_ROCKCHIP`、`ROCKCHIP_VOP2`、`ROCKCHIP_DW_MIPI_DSI`、`ROCKCHIP_DW_HDMI`、`DRM_PANEL_RASPBERRYPI_TOUCHSCREEN`、`PHY_ROCKCHIP_INNO_DSIDPHY`、`I2C_RK3X`，以及 HDMI 供电所依赖的 RK809 PMIC（`MFD_RK8XX_I2C`、`REGULATOR_RK808`），使 `rockchipdrm` 在约 1s 就完成 probe（PMIC 仍是模块时 HDMI 组件会 deferred probe，拖到 ~3s）。
- GKI 启用 `DRM_CLIENT_LOG`（默认客户端为 `log`）与 `DRM_SIMPLEDRM`（保留，作为无显示控制器时的兜底），`rockchipdrm` 通过 `drm_client_setup()` 注册 `drm_log` 控制台，内核日志从约 1s 起直接画在屏幕上。
- 内核命令行增加 `console=drm_log`（放在 `console=ttyS2` 之前）与 `log_buf_len=4M`。
- `drm_log` 增加补丁：默认不再周期性提交 scanout（`drm_client_lib.flush_interval_ms` 默认 0，靠 VOP 持续扫描同一块 framebuffer 直接显示内容），并补齐静默失败路径的日志（`vendor/6xyun/source/patches/kernel/boot-console/0001-drm-log-batch-flush.patch`）。
- **不改 U-Boot、不改设备树、不做 simple-framebuffer 交接**：`CONFIG_VIDEO_REMOVE` 保持默认开启，U-Boot 跳转前关闭自己的窗口/时钟，内核从复位状态初始化显示。

## Capabilities

### New Capabilities

- `kernel/boot-console`: 定义内核启动期把控制台日志输出到显示设备的行为契约，包括最早可见时机、DSI 优先与 HDMI 回退、失败不阻塞启动，以及不启用 `fbcon`/虚拟终端的约束。

## Impact

- GKI：`kernel-6.18/common/arch/arm64/configs/gki_defconfig`、`kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment`
- 内核补丁：`kernel-6.18/common/drivers/gpu/drm/clients/drm_log.c`（补丁登记在 `vendor/6xyun/source/patches/kernel/boot-console/`）
- 产品树：`vendor/6xyun/product/orangepi_3b/BoardConfig.mk`（内核命令行）
- 不改动：U-Boot、板级设备树、`rockchipdrm` 驱动源码、Android 用户态
- 影响面：`rockchipdrm` 及其依赖从 vendor 模块变成 GKI vmlinux 的一部分；`rockchipdrm.ko` 不再出现在模块列表
- 会失去 0~1s 的屏幕日志（这段只能靠串口），换取可靠、可持续到用户态接管的显示路径