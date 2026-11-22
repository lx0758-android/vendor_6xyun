# Proposal

## Why

设备目前只配置了 HDMI 输出，显示形态和能力都受限：

- HDMI 只有基础验证，`wm size` 为 1024x768，需要确认 EDID 与首选模式选择是否正确；
- 板级没有启用 MIPI DSI：SoC 的 `dsi0`/`dsi1` 节点默认 `disabled`（`rk356x-base.dtsi:773`、`:801`），板级没有 panel/触摸/背光节点，`CONFIG_PHY_ROCKCHIP_INNO_DSIDPHY` 与面板驱动都没有启用；
- 目标面板是 Raspberry Pi 7 寸触摸屏（800x480，DSI1 + I2C1，FT5426 触摸）。AOSP 侧当前黑屏，既有 gralloc 抢占 DRM master 与 DSI 连接器无人 probe 的原因，也有 modeline 的原因：主线的 849（60Hz）在本板克隆面板上横移并串色；
- 7 寸 800x480 在当前 `ro.sf.lcd_density=240` 下逻辑尺寸约 533x320，UI 不可用；
- 板级 DSI 接口（30-pin FPC）只引出 DSI1 差分、I2C1、3V3 与 GND，没有触摸中断网络，触摸只能轮询；
- 需要 HDMI 与 DSI 同时可用，并保证触摸、密度、多显示行为一致。

## What Changes

- **DSI 面板**：只改 `rk3566-orangepi-3b-v1.1.dts`，使能 DSI1/DPHY1/VP1 与 I2C1，增加 `panel@45`；启用 RPi 面板驱动与 DSI PHY；把 modeline 的 `htotal` 改为 `800 + 1 + 2 + 1`（804）、`vtotal` 改为 539，clock 不变，刷新率 59.95Hz（59.94 档）。
- **背光**：面板驱动注册标准 `backlight_device`（写入 `REG_PWM`），让框架与 recovery 有 `brightness`/`max_brightness` 可用；不新增 `pwm-backlight` 节点。山寨面板忽略 PWM 时只是没有亮度变化，驱动不做假数据。
- **触摸**：移植 FT5426 I2C 轮询驱动并修正卸载/挂起/输入属性；本期单点交付，DT 不配置中断。
- **多显示与主显示**：HDMI（EDID 首选模式）与 DSI（面板固定模式）并发；DSI 作为内部显示优先作为主显示，DSI 缺失时 HDMI 为主显示。
- **密度**：DSI 使用 `/vendor/etc/displayconfig/` 的 per-display `densityMapping`（800x480 目标 160 或 120）；HDMI 由系统按 xdpi/ydpi 计算；`ro.sf.lcd_density` 只作为内部屏回退。
- **构建交付**：面板、DSI PHY、触摸三个模块登记进 `_ORANGEPI3B_MODULE_OUTS`；补 `gki/aarch64/symbols/6xyun` 缺失符号。
- **显示失败回退**：DSI 失败仍可用 HDMI，HDMI 缺失仍可用 DSI；无面板时不产生幽灵显示/输入设备。
- **恢复模式**：DSI 让 recovery 的 minui 首次走真实 DRM 路径，暴露了像素格式回落 RGB565 导致 `gr_clear()` 越界崩溃、以及 800x480 下菜单超出屏幕的问题；以板级 `TARGET_RECOVERY_PIXEL_FORMAT` 与设备侧 UI（`TARGET_RECOVERY_UI_LIB`）修复，保证 recovery 与 fastbootd 可用。

明确不做：

- 不做 U-Boot 或内核开机 Logo（另案评估）；
- 不做 GPU 驱动与 GPU 用户态（已由独立变更交付，不在本变更范围）；
- 不做 10bit、高刷、自适应同步；
- 不做 DSI 转 eDP/LVDS；
- 不引入新的显示 HAL；
- 不做多点触摸（硬件支持，但本期按单点交付）。

## Capabilities

### New Capabilities

- `device/display-outputs`：HDMI/DSI 输出、模式选择、主显示、多显示、per-display 密度与回退。
- `device/touch-input`：触摸设备暴露、单点能力、坐标/方向、挂起恢复与无硬件时的行为。

## Impact

- 内核：`panel-raspberrypi-touchscreen` modeline 与背光设备、`phy-rockchip-inno-dsidphy`、FT5426 触摸驱动、`rk3566-orangepi-3b-v1.1.dts`、模块登记、KMI 符号。
- 设备：新增 `/vendor/etc/displayconfig/display_port_<n>.xml`；`ro.sf.lcd_density` 可能调整；无新增 HAL。
- 验证面：`/sys/class/drm/*/modes`、`dumpsys SurfaceFlinger --display-id`、`dumpsys display`、`getevent -l`、`wm size` 与 density；恢复侧增加 `adb reboot recovery` / `adb reboot fastboot` 的显示与菜单完整性。
- 范围：只覆盖 v1.1；v2.1 保持现状，后续如需支持在 v2.1 DTS 追加相同节点。
