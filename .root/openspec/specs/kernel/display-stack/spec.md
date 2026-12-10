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

### Requirement: 显示控制器直接扫描 AFBC 缓冲

显示控制器 MUST 能直接扫描设备声明支持的 AFBC 布局缓冲，并输出正确的颜色与几何；AFBC 层与线性层 MUST 能在同一显示上正确叠加。当 AFBC 层是唯一可见层时，系统 MUST 仍能完成显示；若硬件无法在该配置下出图，系统 MUST 通过合成路径回退保证画面可见，而不是黑屏或挂起。

#### Scenario: AFBC 层单独出图

- **WHEN** 只有一层 AFBC 缓冲需要显示
- **THEN** 屏幕输出该层内容，颜色正确，无花屏、黑屏或挂起

#### Scenario: AFBC 与线性层叠加

- **WHEN** 同一显示上同时存在 AFBC 层与线性层
- **THEN** 两层按各自位置正确叠加，互不干扰

#### Scenario: 4:2:2 AFBC 扫描

- **WHEN** 一层 YUYV 或 Y210 AFBC 缓冲提交到 Cluster 平面
- **THEN** 显示控制器按 YUV422 AFBC 解码，U/V 顺序正确，无偏色

#### Scenario: YUV AFBC 扫描

- **WHEN** 一层 YU08/YU10 AFBC 缓冲提交到 Cluster 平面
- **THEN** 显示控制器按 AFBC 解码并正确输出 Y/U/V，无偏色或块错位
- **AND** modifier 不带 YTR/SPLIT，源宽度为 4 像素整数倍

#### Scenario: 客户合成目标为 AFBC

- **WHEN** 合成器把一块 AFBC 缓冲作为客户合成目标（最底层）提交，且其上方还有线性层
- **THEN** 客户合成目标与上层内容按主序正确叠加，画面完整

#### Scenario: 组合不受支持

- **WHEN** 请求的格式、布局或尺寸组合不被显示控制器支持
- **THEN** 该提交被明确拒绝，上层可回退到线性或 GPU 合成，内核不崩溃

### Requirement: AFBC 源矩形对齐限制必须可见

显示控制器对 AFBC 源矩形存在对齐限制时，驱动 MUST 让该限制对上层可见：MUST 拒绝不满足限制的提交，或以可见错误记录该情况；MUST NOT 静默裁剪源矩形并把缺列画面输出到屏幕。

#### Scenario: 非对齐的源矩形

- **WHEN** 上层以不满足对齐要求的源矩形提交 AFBC 层
- **THEN** 驱动拒绝该提交或在日志中给出明确错误，屏幕不出现缺列或错误内容

#### Scenario: 对齐的源矩形

- **WHEN** 上层以满足对齐要求的源矩形提交 AFBC 层
- **THEN** 提交成功，画面完整
