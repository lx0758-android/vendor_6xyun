# device/bluetooth-stack Specification

## Purpose

定义 OrangePi-3B 板载 UWE5622 组合芯片的蓝牙契约：控制器由 SDIO 核与蓝牙 tty 驱动暴露为 `/dev/ttyBT0`，芯片 PSKEY/RF/使能由内核在 rfkill 上电路径完成，用户态 HCI HAL 以 H4 直接收发；系统声明蓝牙与 BLE 特性，支持开关、扫描、配对与 A2DP 软件音频，并在控制器不可用时保持系统稳定。

## Requirements

### Requirement: 缺少蓝牙栈时系统优雅降级

蓝牙控制器不可用、驱动缺失或 HAL 初始化失败时，系统 MUST 正常完成开机，且 MUST 保证界面与系统服务不因蓝牙不可用而崩溃或反复重启；调用方 MUST 得到"不可用"结果而不是异常。

#### Scenario: 开机完成且界面不崩溃

- **WHEN** 设备在蓝牙控制器不可用或蓝牙 HAL 未启动的状态下启动并进入开发者选项与设置界面
- **THEN** 开机完成，设置进程无崩溃记录

#### Scenario: 蓝牙状态查询返回不可用

- **WHEN** 应用或系统服务查询蓝牙适配器状态
- **THEN** 返回不可用状态而非异常，调用方按不可用处理

#### Scenario: 蓝牙相关系统组件稳定

- **WHEN** 系统运行一段时间并多次进出设置界面
- **THEN** 蓝牙相关系统组件不出现反复重启或持续错误日志

#### Scenario: HAL 初始化失败

- **WHEN** 蓝牙 HAL 因设备节点缺失或固件不可用而初始化失败
- **THEN** 失败被记录并上报给框架，蓝牙保持关闭，系统其余功能不受影响

### Requirement: 板载组合芯片驱动与固件以板级模块交付

板级内核 MUST 以模块形式提供板载 UWE5622 组合芯片的 SDIO 核心、WiFi 与蓝牙驱动，且 MUST NOT 把这些驱动编入共享 GKI。驱动所需的蓝牙配置文件与芯片固件 MUST 随厂商镜像安装到系统固件搜索路径。

#### Scenario: 模块产物存在

- **WHEN** 构建板级内核后检查板级模块产物目录
- **THEN** 存在组合芯片核心、WiFi 与蓝牙三个模块，且共享内核配置未新增这些驱动选项

#### Scenario: 固件在启动后可加载

- **WHEN** 系统启动并首次使能无线功能
- **THEN** 内核能从厂商固件路径加载芯片固件与蓝牙配置文件，加载失败时给出明确错误

### Requirement: 蓝牙 HCI 以设备侧 tty 暴露

蓝牙驱动 MUST 在启动后提供一个可供用户态读写的 tty 设备，作为 HCI 的物理传输；该设备 MUST 具备固定的设备节点权限，且 MUST NOT 依赖内核 HCI 设备或 HCI 线路规程。

#### Scenario: 设备节点存在

- **WHEN** 蓝牙驱动模块加载完成
- **THEN** 存在蓝牙 tty 设备节点，且其属主与权限允许蓝牙服务读写

#### Scenario: 不创建内核 HCI 设备

- **WHEN** 检查启动后的内核 HCI 设备列表
- **THEN** 蓝牙能力不依赖内核创建的 HCI 设备，HCI 传输由用户态 HAL 直接持有

### Requirement: 提供 HCI HAL 默认实例

设备 MUST 提供 `android.hardware.bluetooth.IBluetoothHci` 的默认实例，且该实例 MUST 真正通过蓝牙 tty 收発 HCI 命令、ACL、SCO 与 ISO 数据；仅注册接口而不传输数据不视为满足本要求。

#### Scenario: HAL 服务注册成功

- **WHEN** 系统启动并完成硬件接口检查
- **THEN** 蓝牙 HCI HAL 实例存在，接口声明无缺失或冲突

#### Scenario: 数据通路可用

- **WHEN** 框架初始化 HAL 并下发 HCI 命令
- **THEN** 命令经 tty 送达控制器，控制器事件经同一通路返回给框架

#### Scenario: 空壳实现被判定为不合规

- **WHEN** HAL 初始化后不转发任何 HCI 数据
- **THEN** 蓝牙无法启用，评审判定为不满足本要求

### Requirement: 芯片初始化由内核在射频上电路径完成

蓝牙芯片的 PSKEY、射频参数与核心使能命令 MUST 由内核驱动在射频开关上电时通过芯片传输层完成，MUST NOT 依赖闭源用户态工具或额外的 HCI 线路规程。该初始化 MUST 可重复执行且仅在每次上电后生效一次。

#### Scenario: 上电触发初始化

- **WHEN** 用户态解除蓝牙射频开关的软阻塞
- **THEN** 内核完成芯片上电与厂商初始化，日志中可见明确的初始化完成记录

#### Scenario: 重复解除阻塞

- **WHEN** 射频开关在上电状态下被再次解除阻塞
- **THEN** 初始化不重复下发，芯片保持可用

#### Scenario: 初始化失败

- **WHEN** 配置文件缺失或厂商命令返回错误
- **THEN** 芯片重新下电、射频开关保持阻塞，并记录可定位的错误

### Requirement: 声明蓝牙与低功耗蓝牙系统特性

设备 MUST 声明经典蓝牙与低功耗蓝牙系统特性，使系统启动蓝牙管理服务并让应用查询返回支持。

#### Scenario: 应用查询蓝牙特性

- **WHEN** 应用查询系统是否支持经典蓝牙与低功耗蓝牙
- **THEN** 两项查询均返回支持

#### Scenario: 特性声明与实际能力一致

- **WHEN** 审查设备声明的硬件特性列表
- **THEN** 蓝牙条目存在，且与 HAL 和驱动实际提供的控制器能力一致

### Requirement: 蓝牙可开关、可扫描并可完成配对

设备 MUST 支持通过标准框架接口启用与禁用蓝牙；启用后 MUST 能发现周边设备并完成一次配对，过程无崩溃与无限重试。

#### Scenario: 启用与禁用

- **WHEN** 请求启用蓝牙，随后再请求禁用
- **THEN** 状态依次变为已启用与已禁用，可重复切换而不失败

#### Scenario: 发现周边设备

- **WHEN** 蓝牙已启用且周边存在可发现设备
- **THEN** 扫描返回该设备，结果包含可用的地址与名称信息

#### Scenario: 完成配对

- **WHEN** 选择一个可配对设备并发起配对
- **THEN** 配对完成并进入已配对状态

### Requirement: 经典蓝牙音频通路可用

设备 MUST 通过框架标准的蓝牙音频 HAL 提供软件音频通路，使已配对的音频设备可以完成 A2DP 播放；在具备 telephony 的产品上还 MUST 支持 HFP 通话。未提供厂商 offload 实现时 MUST 使用软件编解码器。

#### Scenario: 音频设备播放

- **WHEN** 已配对的蓝牙音频设备被选为媒体输出
- **THEN** 音频经蓝牙音频 HAL 编码并播放，无持续断音

#### Scenario: 通话音频

- **WHEN** 产品具备 telephony 且已配对的蓝牙耳机进入通话场景
- **THEN** 通话音频经蓝牙音频 HAL 的软件通路收发

#### Scenario: 无 telephony 的产品

- **WHEN** 产品不提供 telephony（`android.hardware.telephony` 未声明）
- **THEN** HFP 通话不纳入本阶段验收，A2DP 媒体播放仍 MUST 可用

#### Scenario: 音频 HAL 缺失

- **WHEN** 设备未提供蓝牙音频 HAL
- **THEN** 蓝牙配对与数据传输仍可用，音频类 profile 不可用并给出明确日志

### Requirement: 蓝牙服务以最小安全上下文运行

蓝牙 HAL 与相关设备节点 MUST 使用独立的最小权限上下文：HAL 只获得其实际使用的设备、能力与属性访问权，tty 与射频开关设备节点 MUST 具备明确的标签与属主；策略违规 MUST NOT 阻塞开机，但相关告警 MUST 在评审记录中列出。

#### Scenario: 服务正常启动

- **WHEN** 初始化进程启动蓝牙 HAL 服务
- **THEN** 服务以声明的受限用户与能力启动，未获得无关权限

#### Scenario: 访问蓝牙设备节点

- **WHEN** HAL 打开蓝牙 tty 并写入射频开关设备
- **THEN** 访问被策略允许，系统日志中不出现该服务导致的权限拒绝记录

### Requirement: 首次使能需在框架初始化超时内完成

蓝牙 HAL 的初始化 MUST 在框架等待 HAL 就绪的超时时间内返回成功；若芯片首次上电耗时可能超过默认超时，设备 MUST 通过产品配置放宽该超时或提前完成上电，MUST NOT 让首次使能固定失败。

#### Scenario: 首次使能成功

- **WHEN** 设备首次使能蓝牙且芯片需要下载固件与配置
- **THEN** HAL 在框架超时内返回成功，蓝牙进入可用状态

#### Scenario: 超时未放宽

- **WHEN** 首次上电耗时超过框架默认超时且未做任何放宽
- **THEN** 初始化失败可被稳定复现，评审判定为不满足本要求

### Requirement: 实现不得修改上游 AOSP 代码

本能力的实现 MUST 通过板级内核配置、厂商源码目录与产品树完成，MUST NOT 修改 `frameworks/`、`hardware/interfaces/`、`packages/modules/Bluetooth/` 等上游目录中的源码。

#### Scenario: 上游目录无改动

- **WHEN** 审查本变更的代码改动范围
- **THEN** 改动只出现在板级内核、厂商源码与产品树目录，上游目录无差异

#### Scenario: 复用上游公共库

- **WHEN** 厂商 HAL 需要 HCI 组包能力
- **THEN** 以链接上游静态库或复制到厂商目录的方式复用，不直接改动上游实现
