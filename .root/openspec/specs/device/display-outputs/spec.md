# device/display-outputs Specification

## Purpose
定义设备对 HDMI 与 MIPI DSI 两类显示输出的行为契约：模式必须来自各自的能力来源，主显示选择必须明确，多显示必须能并发且互不干扰，密度必须按每块显示可用，任一输出失败都能回退。

## Requirements

### Requirement: 显示输出按各自能力选择模式

HDMI 输出 MUST 在提供 EDID 时使用其首选模式；DSI 输出 MUST 使用面板驱动提供的固定模式；两者 MUST NOT 互相套用对方的模式来源。

#### Scenario: HDMI 有 EDID

- **WHEN** HDMI 显示器提供 EDID
- **THEN** 系统采用其中首选模式，分辨率与刷新率与显示器能力一致

#### Scenario: HDMI 无 EDID

- **WHEN** HDMI 接口读不到 EDID
- **THEN** 系统使用安全默认模式完成显示，且状态、模式列表与 EDID 长度可被读取用于定位

#### Scenario: DSI 面板

- **WHEN** DSI 面板完成探测
- **THEN** 系统使用面板驱动提供的固定模式，不因读不到 EDID 而回退到通用默认模式；实际 vrefresh 可从模式状态读取

#### Scenario: 热插拔

- **WHEN** HDMI 显示器在开机后被连接或更换
- **THEN** 系统重新读取能力信息并切换到对应首选模式，无需重启；DSI 内部面板不受影响

### Requirement: 主显示选择明确

当 DSI 与 HDMI 同时存在时，系统 MUST 以内部 DSI 作为主显示；DSI 不存在或探测失败时，系统 MUST 以 HDMI 作为主显示。主显示选择 MUST 能从系统显示状态中核对。

#### Scenario: 双屏同时存在

- **WHEN** HDMI 与 DSI 同时连接并完成初始化
- **THEN** DSI 是主显示，系统显示状态能明确指出这一点

#### Scenario: DSI 不存在

- **WHEN** 开机时 DSI 面板未探测成功
- **THEN** HDMI 被选为主显示并完成开机

### Requirement: 多显示可并发

设备 MUST 支持 HDMI 与 DSI 同时输出；每块显示 MUST 维护自己的模式与合成，任一显示的热插拔或重新配置 MUST NOT 重置另一块显示。

#### Scenario: 双屏同时输出

- **WHEN** HDMI 与 DSI 同时连接
- **THEN** 两块显示各自输出正确画面，系统能枚举到两个显示设备

#### Scenario: 一块屏热插拔

- **WHEN** HDMI 被拔出或重新插入
- **THEN** DSI 显示保持当前模式与画面，不出现闪断或重新初始化

#### Scenario: 硬件无法并发

- **WHEN** 当前配置无法同时驱动两块显示
- **THEN** 系统保留主显示可用，并在日志与显示状态中给出明确错误，不出现开机挂起

### Requirement: 显示密度与逻辑尺寸可用

每块显示的密度 MUST 来自显式的 per-display 配置或系统按该显示能力计算的结果；MUST NOT 让任一显示出现不可用的 UI 缩放。内部显示没有 per-display 配置时 MAY 回退到全局密度，但 MUST 记录限制。

#### Scenario: 内部 DSI 密度

- **WHEN** DSI 面板以 800x480 初始化且存在对应的 `/vendor/etc/displayconfig/` 配置
- **THEN** 系统按该配置的密度映射设置 DSI 的密度，逻辑尺寸与 800x480 匹配，UI 可操作

#### Scenario: 外部 HDMI 密度

- **WHEN** HDMI 显示器以某个分辨率初始化
- **THEN** 该显示的密度由系统按其物理尺寸或显示能力计算，不依赖内部屏的全局密度属性

#### Scenario: 全局密度回退

- **WHEN** 内部显示没有 per-display 配置
- **THEN** 系统使用全局密度作为回退，并在验收记录中明确该限制；外部显示仍按自身能力计算

### Requirement: 显示失败可回退

任一显示输出初始化失败时，系统 MUST 保持另一块显示可用并完成开机；MUST NOT 因单块显示失败导致 init 或合成器挂起，也 MUST NOT 暴露不存在的显示设备。

#### Scenario: DSI 失败

- **WHEN** DSI 面板或 PHY 探测失败
- **THEN** HDMI 仍可完成开机与显示，错误可在日志与 DRM 状态中定位

#### Scenario: HDMI 缺失

- **WHEN** 开机时没有连接 HDMI
- **THEN** DSI 面板仍可作为主显示完成开机

#### Scenario: 无面板硬件

- **WHEN** DSI 面板未连接或探测失败
- **THEN** 系统不产生可用的 DSI 显示设备，不影响 HDMI 与其他显示

#### Scenario: 连接状态抖动

- **WHEN** HDMI 的 HPD 在短时间内反复变化
- **THEN** 系统 MUST NOT 向客户端暴露无法完成 modeset 的显示（例如只剩占位模式、每帧提交失败），并在下一次稳定连接后恢复正常显示

### Requirement: 恢复模式与 fastbootd 必须能完整显示

recovery 与 fastbootd MUST 在 DSI 面板上初始化显示并完整渲染界面；MUST NOT 因显示后端（像素格式、菜单布局）问题崩溃、界面被裁切，或让 init 反复重启恢复服务。

#### Scenario: 进入 recovery

- **WHEN** 设备以 recovery 启动且 DSI 面板可用
- **THEN** 界面完整显示（标题与全部菜单项可见或可滚动到达），颜色正常，进程不崩溃

#### Scenario: 进入 fastbootd

- **WHEN** 主机执行 `adb reboot fastboot`
- **THEN** fastbootd 界面正常显示，主机能识别到 fastboot 设备并完成动态分区刷写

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
