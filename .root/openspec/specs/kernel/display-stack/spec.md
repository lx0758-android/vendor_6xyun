# kernel/display-stack Specification

## Purpose

约束 Orange Pi 3B 内核显示驱动对上层暴露的稳定行为：面板背光必须走标准 backlight 接口并支持固定电平模式，DSI 主机在无面板时不得阻塞 DRM master，也不得暴露不存在的显示设备。

## Requirements

### Requirement: 面板背光通过标准 backlight 设备暴露

DSI 面板驱动 MUST 注册标准 backlight 设备，提供 `brightness`、`actual_brightness` 与 `max_brightness`；亮屏与熄屏 MUST 通过 backlight 的 blank 语义控制，恢复模式 MUST 能读取 `max_brightness`。

#### Scenario: 背光设备注册

- **WHEN** DSI 面板完成 probe
- **THEN** `/sys/class/backlight/<panel>/` 下存在 `brightness`、`actual_brightness`、`max_brightness`，且 `max_brightness` 与驱动量程一致

#### Scenario: 熄屏与亮屏

- **WHEN** 显示进入 blank 或从 blank 恢复
- **THEN** 驱动通过背光 blank 语义把背光关到 0 或恢复到当前请求电平，面板电源时序不被破坏

#### Scenario: recovery 读取背光

- **WHEN** 设备进入 recovery
- **THEN** `InitScreensaver()` 能读到 `max_brightness`，日志中不出现 `Failed to read max brightness`

### Requirement: 不支持调光的面板支持固定背光电平

面板 MAY 通过设备树声明固定背光电平。声明后，驱动 MUST 将所有非 0 亮度请求收敛为该电平；相同电平 MUST NOT 重复写亮度寄存器；0 MUST 仍然写 0 以保持熄屏语义。

#### Scenario: 连续亮度请求

- **WHEN** 面板声明了固定背光电平，上层连续下发不同的亮度值
- **THEN** 所有非 0 请求都映射为同一个固定电平，`actual_brightness` 保持该值，寄存器只在首次或电平变化时写入

#### Scenario: 熄屏

- **WHEN** 面板声明了固定背光电平且显示进入 blank
- **THEN** 驱动仍向亮度寄存器写 0；恢复亮屏时写回固定电平

#### Scenario: 未声明固定电平

- **WHEN** 面板未声明固定背光电平
- **THEN** 驱动按上层请求值写入亮度寄存器，行为与标准可调光面板一致

### Requirement: DSI 主机不得因无客户端阻塞 DRM master

DSI 主机在限定时间内没有 DSI 客户端 attach 时 MUST 完成 DRM component 注册；component bind 在无面板时 MUST 跳过 DSI encoder，使 DRM master 仍能绑定；MUST NOT 暴露无面板的 DSI connector。

#### Scenario: 无面板开机

- **WHEN** 开机时 DSI 面板不存在或探测失败
- **THEN** DSI 主机在限定时间后完成 component 注册，DRM master 成功绑定并创建 `/dev/dri/card0`

#### Scenario: 面板正常 attach

- **WHEN** DSI 面板在限定时间内完成 attach
- **THEN** 兜底机制取消，DSI encoder 与显示管线按原流程创建，面板正常出图

#### Scenario: 无客户端超时

- **WHEN** 限定时间内始终没有 DSI 客户端 attach
- **THEN** 控制器自行注册为 component，bind 跳过 DSI encoder 并返回成功，不产生可被上层枚举的幽灵 DSI 显示

#### Scenario: 组件解绑

- **WHEN** 无面板路径绑定过的 DSI component 被解绑
- **THEN** 驱动不得释放未启用的时钟或电源，解绑过程不产生错误
