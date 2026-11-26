# Proposal

## Why

当前设备从按下电源到内核 `rockchipdrm` 接管之间有一段纯黑屏：U-Boot 阶段**没有**RK3566 的显示控制器（VOP2）驱动，屏幕最早只能在系统起来后点亮。这段时间没有 logo、没有启动日志，出问题时也缺少"固件是否还活着"的直观反馈。上游已在 2026 年给出 VOP2 补丁系列（尚未合入主线），硬件侧的 DSI 控制器与 D-PHY 驱动在本地 U-Boot 中也已具备，是把显示提前到引导阶段的合适时机。

## What Changes

- **backport VOP2 与 RK3568 HDMI 输出**：引入 `rk_vop2.c`/`rk3568_vop.c`/`rk3568_hdmi.c` 与寄存器头文件，并补齐 `CONFIG_DISPLAY`/`VIDEO_BRIDGE`/`VIDEO_REMOVE` 等配置，使 U-Boot proper 能驱动显示控制器。
- **新增 7" DSI 面板能力**：按内核 `panel-raspberrypi-touchscreen.c` 移植 U-Boot 面板驱动（tc358762 DSI→DPI 桥初始化），通过 I2C 0x45 控制面板板上的 ATtiny 背光（`REG_PWM`），不实现触摸。
- **显示优先级**：新增可选设备树属性 `rockchip,vp-priority`，实现"内置 DSI 优先、失败回退 HDMI"。v2.1 板没有 DSI 节点，自然只走 HDMI。
- **早期视觉反馈**：U-Boot 阶段显示内置 logo，并把控制台同时输出到屏幕（`stdout=serial,vidconsole`），串口始终保留。
- **内存预算约束**：显式设置 `VIDEO_ROCKCHIP_MAX_XRES/YRES` 并对超过上限的 HDMI EDID 模式做钳制，避免帧缓冲挤压现有启动缓冲区与 OP-TEE 保留区。
- **内核交接**：退出前关闭 VOP2 平面/桥并下电 D-PHY，避免内核 DRM 接管时 VOP IOMMU 报错或残留花屏。
- 不修改 AOSP 上游；改动集中在 U-Boot 树（沿用本地提交方式）与板级 defconfig/DTS overlay。

## Capabilities

### New Capabilities

- `bootloader/early-display`: 引导阶段显示的行为契约——显示控制器与面板/背光的初始化、内置屏优先与 HDMI 回退、logo 与控制台输出、失败可见性、向内核交接，以及帧缓冲的内存约束。

### Modified Capabilities

无。`device/display-outputs` 描述的是系统（内核/合成器）阶段的显示契约，本变更不改变其要求；U-Boot 阶段的单显示与回退行为由新能力单独约束。

## Impact

- U-Boot 驱动：`u-boot/drivers/video/rockchip/`（新增 VOP2/HDMI）、`u-boot/drivers/video/panel-raspberrypi-touchscreen.c`（新增面板）、`u-boot/drivers/clk/rockchip/clk_rk3568.c`（VPLL/assigned clock）
- U-Boot 配置：`u-boot/configs/orangepi-3b-rk3566_defconfig`
- 板级设备树：`u-boot/arch/arm/dts/rk3566-orangepi-3b-v1.1-u-boot.dtsi`（HDMI/DSI/i2c1/panel/vp-priority）
- 板级环境：`u-boot/board/xunlong/orangepi-3b-rk3566/orangepi-3b-rk3566.env`（`stdout`）
- 视觉资源：`u-boot/tools/logos/orangepi-3b-rk3566.bmp`（可选自定义 logo）
- 内存布局：`u-boot/include/configs/orangepi-3b-rk3566.h` 的区段表需要补充"帧缓冲占 DRAM 顶部"的说明与核算
- 依赖：上游 `video: rockchip: VOP2 and HDMI output for RK3568`（9 补丁）与 `Rockchip VOP2 support` v6（DSI/video bridge 相关补丁）
- 不影响：Android 用户态、HAL、分区表、AVB/fastboot 流程与内核设备树