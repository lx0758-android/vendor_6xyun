# Spec Delta

## MODIFIED Requirements

### Requirement: 面板亮度必须通过标准背光接口暴露

DSI 面板 MUST 注册标准背光设备，提供 `brightness`、`actual_brightness` 与 `max_brightness`；合成器 MUST 能写入 `brightness` 与 `bl_power`。支持调光的面板，写入亮度 MUST 反映到面板亮度寄存器；不支持调光的面板 MUST 通过设备树声明固定电平，此时所有非 0 亮度请求 MUST 收敛为同一电平，相同电平 MUST NOT 重复写寄存器。

#### Scenario: 调节面板亮度

- **WHEN** 框架或用户向 `/sys/class/backlight/<device>/brightness` 写入不同值
- **THEN** 驱动把对应值写入面板亮度寄存器，`max_brightness` 与实际量程一致

#### Scenario: 不支持调光的面板

- **WHEN** 面板在设备树声明了固定背光电平，框架连续下发不同的亮度请求
- **THEN** 所有非 0 请求都收敛为声明的固定电平，`actual_brightness` 保持该电平，重复请求不产生寄存器写入；熄屏时仍写 0

#### Scenario: 合成器写入背光

- **WHEN** 合成器通过标准 backlight sysfs 下发亮度
- **THEN** 写入 MUST 成功，不得因文件 ownership/mode 返回 EACCES；亮度命令失败不得在连续步进时造成可见闪屏

#### Scenario: recovery 屏保

- **WHEN** 设备进入 recovery
- **THEN** `InitScreensaver()` 能读到 `max_brightness`，日志中不出现 `Failed to read max brightness`

## ADDED Requirements

### Requirement: 无显示输出时以无头模式完成开机

当 DSI 面板不存在且没有任何可用显示连接时，系统 MUST 仍然创建 DRM 设备并让 SurfaceFlinger 以 headless null-display 完成开机；DSI 控制器 MUST NOT 因等待永不 attach 的面板组件而阻塞 DRM master，且 MUST NOT 暴露无面板的 DSI connector。

#### Scenario: 无 DSI 且无 HDMI

- **WHEN** 开机时未连接 DSI 面板，也未连接 HDMI 显示器
- **THEN** `/dev/dri/card0` 存在，SurfaceFlinger 以 1024x768 headless 主显示完成开机，adb 与系统服务可用

#### Scenario: 无 DSI 但有 HDMI

- **WHEN** 开机时未连接 DSI 面板，HDMI 显示器已连接
- **THEN** HDMI 作为主显示完成开机

#### Scenario: DSI 面板存在

- **WHEN** DSI 面板正常 probe 并 attach
- **THEN** DSI 仍作为内部主显示完成开机，HDMI 与 DSI 的并发行为不变

#### Scenario: 无面板的 DSI 控制器

- **WHEN** DSI 控制器已 probe 但限定时间内没有面板 attach
- **THEN** 控制器自行完成 component 注册但跳过 DSI encoder，不产生可被上层枚举的幽灵 DSI 显示