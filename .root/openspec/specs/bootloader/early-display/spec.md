# bootloader/early-display Specification

## Purpose

定义设备在引导程序阶段驱动内置 DSI 面板与 HDMI 的行为契约：谁先亮、采用什么模式、显示什么内容、失败如何回退，以及如何把显示资源安全交给系统。

## Requirements

### Requirement: 引导阶段必须在内核启动前提供显示

设备 MUST 在加载 Android 内核之前完成显示控制器与所选面板或显示器的初始化，并输出至少一张静态画面或引导文本，使"固件仍在运行"可被直接观察。

#### Scenario: 存在可用显示

- **WHEN** 设备上电，且内部面板或 HDMI 显示器至少一个可用
- **THEN** 内核开始加载前，所选显示已点亮并显示引导程序画面

#### Scenario: 掉电冷启动

- **WHEN** 设备从完全断电状态首次上电，且内置 DSI 面板可用
- **THEN** 首次启动即点亮内置屏，不依赖上一次运行遗留的显示或供电状态，也不需要先由 HDMI 初始化“预热”

#### Scenario: 画面完整

- **WHEN** 内置面板完成初始化并进入视频模式
- **THEN** 画面颜色与内容正确，不出现整屏全白或持续花屏

#### Scenario: 无任何可用显示

- **WHEN** 设备上电但内部面板与 HDMI 均不可用
- **THEN** 引导程序继续启动流程，串口日志保持可用，不等待人工输入

### Requirement: 内置 DSI 优先于 HDMI

当内置 DSI 面板可用时，引导程序 MUST 优先选择 DSI 作为唯一输出；DSI 不可用时 MUST 回退到 HDMI。两者同时可用时 MUST NOT 同时输出。

#### Scenario: 内置屏与 HDMI 同时连接

- **WHEN** v1.1 板型同时连接内置 DSI 面板与 HDMI 显示器
- **THEN** 只有内置 DSI 点亮并显示引导画面，HDMI 不输出

#### Scenario: 内置屏不可用

- **WHEN** v1.1 板型的面板未连接、识别失败或初始化失败
- **THEN** 引导程序回退到 HDMI 并完成过早显示

#### Scenario: 无内置屏的板型

- **WHEN** v2.1 板型启动（设备树中不存在 DSI 节点）
- **THEN** 显示只走 HDMI，且不因缺失面板产生阻塞性错误

### Requirement: 显示模式来自各自的能力来源

DSI MUST 使用面板驱动提供的固定模式；HDMI MUST 优先使用 EDID 中的首选模式；当首选模式超出引导程序帧缓冲上限时，MUST 选择不超过上限的可用模式。内置 DSI 面板的 timing MUST 与 Linux 内核 `panel-raspberrypi-touchscreen.c` 的 modeline 完全一致（800x480、htotal 804、vtotal 539、像素时钟 25,979,400 Hz，59.95 Hz）；MUST NOT 使用 Raspberry Pi 固件的 849（该值在该面板上横移并串色），也 MUST NOT 让两个阶段的 timing 不一致。

#### Scenario: 内置面板模式

- **WHEN** 7 寸 DSI 面板完成初始化
- **THEN** 采用面板固定的 800x480 模式（htotal 804、vtotal 539、25,979,400 Hz，59.95 Hz），与内核 modeline 一致，不因读不到 EDID 而套用通用默认模式

#### Scenario: HDMI 提供 EDID

- **WHEN** HDMI 显示器提供 EDID
- **THEN** 采用其首选模式，画面完整且不越界

#### Scenario: HDMI 模式超出上限

- **WHEN** EDID 首选模式的分辨率超过引导程序帧缓冲上限
- **THEN** 选择一个不超过上限的可用模式，画面正常，不出现内存越界或花屏

### Requirement: 早期反馈包含 logo 与控制台

引导画面 MUST 包含静态 logo，并把引导程序的控制台文本同步输出到屏幕；串口 MUST 始终保留，作为屏幕不可用时的诊断通道。

#### Scenario: 正常启动

- **WHEN** 显示初始化成功
- **THEN** 屏幕先出现 logo，随后出现与串口一致的引导日志

#### Scenario: 冷启动控制台可交互

- **WHEN** 设备掉电冷启动且显示初始化成功
- **THEN** 屏幕出现与串口一致的完整引导日志，并在主循环提示符处接受回车且回显

#### Scenario: 屏幕不可用

- **WHEN** 屏幕初始化失败
- **THEN** 串口仍输出完整引导日志，启动流程不受影响

### Requirement: 帧缓冲不得破坏启动内存约定

引导程序为显示分配的帧缓冲 MUST NOT 与安全世界保留内存、下载缓冲区或内核解压缓冲区重叠；该约束 MUST 能从内存布局与日志中核对。

#### Scenario: 内存布局可核对

- **WHEN** 显示初始化完成
- **THEN** 内存布局输出中包含帧缓冲的起止地址，且与既有区段表无重叠

#### Scenario: 配置过大导致冲突

- **WHEN** 显示配置所需帧缓冲会侵占保留区或启动缓冲区
- **THEN** 引导程序拒绝该配置并继续启动，而不是越界写内存

### Requirement: 显示失败必须可诊断且不阻塞启动

任一输出初始化失败时，引导程序 MUST 记录失败环节（控制器、桥、面板或背光），清理已初始化的部分，并在另一输出可用时继续；无可用输出时 MUST 继续启动。

#### Scenario: 面板识别失败

- **WHEN** 面板 ID 读取失败或返回未知值
- **THEN** 日志明确指出面板识别失败，并回退到 HDMI

#### Scenario: DSI 初始化中断

- **WHEN** DSI 控制器或 D-PHY 已部分初始化后失败
- **THEN** 已初始化的部分被清理或下电，后续 HDMI 初始化不受影响

#### Scenario: 全程无显示

- **WHEN** 所有输出均初始化失败
- **THEN** 设备仍完成启动，错误可在日志中定位

### Requirement: 显示资源必须完整交还系统

引导程序在跳转内核前 MUST 关闭已启用的显示平面与桥并停止相关时钟/供电，使系统显示驱动能无条件接管，MUST NOT 留下会阻塞系统显示初始化的状态。

#### Scenario: 内核接管显示

- **WHEN** 内核显示驱动开始探测
- **THEN** 探测成功，日志中不出现显示控制器 IOMMU 或平面相关错误

#### Scenario: 交接过程画面变化

- **WHEN** 从引导画面切换到系统显示
- **THEN** 允许出现短暂黑屏或切换过程，但不出现持续花屏或残留画面