# Proposal

## Why

Raspberry Pi 7 寸 DSI 面板的 FT5426 由自研轮询驱动（`raspits_ft5426.c`）提供触摸，但当前实现存在协议级缺陷：状态与坐标分两次 I2C 传输读取、未校验触点事件标志、只处理 P1 一个点、原始坐标不做任何滤波。用户实测表现为单指移动瞬移、抬手误报、两指串位、静止按住小幅抖动，已经影响正常使用。

同时，本机是常供电设备，产品规格已固定 `config_useAutoSuspend=false`（`openspec/specs/device/suspend-policy/spec.md`），熄屏后系统不进入自动挂起；AOSP 已提供双击唤醒的框架开关与 Power HAL 模式，但本机既没有打开该开关，Power HAL 也未实现该模式。因此可以在不挂起的前提下补齐"双击屏幕唤醒"。

## What Changes

- 重写 FT5426 轮询驱动的帧读取与上报路径：单次突发读同时取得状态与 5 个触点记录、按事件标志与触点 ID 校验、按 ID 映射 MT slot、支持 5 点、3 点中值 + 2px 上报滞回、轮询周期 17ms → 10ms。
- 把触摸能力声明从"单点"更新为"硬件实际支持的 5 点"，并同步更新 `device/touch-input` 规格中的能力约束。
- 新增双击唤醒功能：内核驱动暴露手势使能节点并在熄屏状态下识别双击、上报 `KEY_WAKEUP`；Power HAL 实现 `Mode.DOUBLE_TAP_TO_WAKE` 与屏幕交互状态跟踪；产品 overlay 打开 `config_supportDoubleTapWake`；补 sysfs 节点权限与 SELinux 标注。
- 在规格中明确双击唤醒的边界：仅在系统未挂起时有效（本机默认不自动挂起；手动 `echo mem` 挂起后失效，因为 DSI 座没有触摸中断线）。
- **BREAKING**（规格语义）：`device/touch-input` 中"本期按单点交付，MUST NOT 声明为多点触摸设备"的要求不再成立，改为交付 5 点并保证多点槽位互不串扰。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `device/touch-input`：新增触摸上报一致性与抖动抑制要求、双击唤醒手势检测与 `KEY_WAKEUP` 上报要求；修改"触摸能力声明与硬件一致"的单点约束为 5 点。
- `device/power-hal`：新增 `DOUBLE_TAP_TO_WAKE` 模式契约（能力声明、结合屏幕交互状态驱动触摸手势使能节点）。

## Impact

- 内核驱动：`kernel-6.18/common/drivers/input/touchscreen/raspits_ft5426.c`、`raspits_ft5426.h`
- 产品 overlay：`vendor/6xyun/product/orangepi_3b/overlay/frameworks/base/core/res/res/values/config.xml`（`config_supportDoubleTapWake`）
- 电源 HAL：`vendor/6xyun/source/hardware/power/Power.cpp`（`setMode` / `isModeSupported`）
- 板级初始化：`vendor/6xyun/product/orangepi_3b/init/init.orangepi_3b.rc`（手势节点权限）
- 板级 sepolicy：`vendor/6xyun/product/orangepi_3b/sepolicy/{file.te,genfs_contexts,hal_power_default.te}`
- 受影响的既有行为：触摸从单点变为 5 点；触摸坐标不再包含单帧尖刺与静止抖动；熄屏状态下触摸事件不再直接分发给应用，而是先进入双击判定。
- 不修改 AOSP 上游代码；触摸与手势改动集中在内核板级驱动与 `vendor/6xyun/`。
- 已知限制：DSI 座无触摸中断网络，系统一旦进入 deep suspend，双击唤醒不生效；该限制由 `device/suspend-policy` 的"默认不自动挂起"策略规避。