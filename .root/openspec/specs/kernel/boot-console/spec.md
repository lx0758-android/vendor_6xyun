# kernel/boot-console Specification

## Purpose

定义内核在启动阶段把控制台日志输出到显示设备的行为契约：由内核自身的显示驱动尽早接管屏幕、在用户态接管前持续输出、遵循设备树决定的 DSI/HDMI 输出选择，并且不引入 `fbcon`/虚拟终端。

## Requirements


### Requirement: 内核启动期必须在显示设备上输出控制台日志

当板级设备树中有可用的显示控制器与面板、且内建显示驱动完成 probe 后，内核 MUST 在用户态接管显示之前把控制台日志渲染到屏幕上。

#### Scenario: 内置面板可用

- **WHEN** 设备冷启动，内置 DSI 面板存在且显示驱动已内建
- **THEN** 在 Android 首帧渲染之前，屏幕上已经出现内核控制台日志

#### Scenario: 无可用显示

- **WHEN** 设备树里没有任何可用的显示控制器/面板
- **THEN** 内核不尝试显示输出，启动流程继续，串口日志保持完整

### Requirement: 启动期显示输出必须走标准 DRM 驱动路径

启动期控制台输出 MUST 由内核自身的 DRM 驱动（`rockchipdrm` + `drm_log` 客户端）完成；MUST NOT 依赖引导程序交付的帧缓冲，也 MUST NOT 在引导程序初始化过的显示硬件上直接写像素。

#### Scenario: 从复位状态接管

- **WHEN** 内核显示驱动 probe 并完成首次 modeset
- **THEN** 日志中不出现 `POST_BUF_EMPTY`、显示控制器 IOMMU 缺页或遗留平面相关错误

#### Scenario: 用户态接管

- **WHEN** Android 合成器完成首次提交
- **THEN** 内核控制台停止绘制，合成器正常显示，串口日志不受影响

### Requirement: 显示输出必须遵循 DSI 优先、HDMI 回退

启动期控制台输出 MUST 使用设备树中实际可用的输出：内置 DSI 可用时输出到 DSI，DSI 不可用时输出到 HDMI。

#### Scenario: 双屏同时连接

- **WHEN** DSI 与 HDMI 都可显示
- **THEN** 内核控制台日志出现在 DSI 面板上

#### Scenario: 只有 HDMI

- **WHEN** 设备没有 DSI 面板但有 HDMI 输出
- **THEN** 内核控制台日志出现在 HDMI 输出上

### Requirement: 显示失败不得阻塞启动

显示驱动 probe 失败或面板不存在时 MUST NOT 阻塞启动，也 MUST NOT 影响串口控制台。

#### Scenario: 面板 probe 失败

- **WHEN** 面板或 DSI PHY 无法 probe
- **THEN** 内核继续启动到用户态，串口日志完整，`dmesg` 中有对应错误

### Requirement: 启动期显示不得引入交互终端

本能力只输出日志：MUST NOT 启用 `VT`、`FRAMEBUFFER_CONSOLE`、`FB`、`DRM_FBDEV_EMULATION` 提供的可交互终端。

#### Scenario: 控制台设备列表

- **WHEN** 系统启动完成
- **THEN** `/proc/consoles` 中存在 `drm_log0`，不存在可交互的 fb/vt 控制台