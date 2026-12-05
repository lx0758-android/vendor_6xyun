# device/video-decoder Specification

## Purpose

定义硬件解码在 Android 媒体框架中的接入与回退：应用通过标准 MediaCodec 使用 VDPU346 解码器，硬件不可用时自动回退软件，能力声明必须与内核实测能力一致。

## Requirements

### Requirement: 硬件解码器通过标准 Codec2 接口注册

设备 MUST 以 Codec2 组件 `c2.rkvdec.avc.decoder` 与 `c2.rkvdec.hevc.decoder` 提供硬件解码，MUST 注册在与现有编码器相同的 AIDL store，并 MUST 通过系统编解码器清单被 MediaCodec 枚举。

#### Scenario: 应用枚举解码器

- **WHEN** 应用查询 H.264 或 HEVC 解码器列表
- **THEN** 列表中包含硬件解码组件，且其名称可由应用显式选择

#### Scenario: 显式选择硬件解码

- **WHEN** 应用指定硬件解码组件创建解码器
- **THEN** 组件成功创建，码流输入与 Surface 输出均可用

### Requirement: 解码能力声明与内核实测能力一致

清单 MUST 只声明实测稳定的格式与规格：H.264、HEVC（含 1080p HEVC Main10）；尺寸与等级不超过内核声明上限；MUST NOT 声明 VP9、AV1、secure 解码或未验证的 10bit 规格。能力声明 MUST 反映实际帧率边界与依赖的搬运路径：1080p 稳定 30fps（Main10 走 RGA2 10bit unpack，实测 30fps）；4K 8bit 在 RGA 直写 + 异步拷贝路径下实测 30fps（H.264/HEVC），回退到 CPU 拷贝时约 25–29fps；4K Main10 经 RGA2 平均约 30fps，但单帧尖峰 45–50ms、观看抖动，MUST NOT 声明为平滑 4K 实时，应用需要平滑 4K Main10 时 SHOULD 使用 NV15 直出路径（另见 `orangepi-3b-nv15-direct-scanout`）或降级到 ≤1080p。

#### Scenario: 能力清单审查

- **WHEN** 检查系统编解码器清单
- **THEN** 硬件解码器只声明 H.264 与 HEVC，且不存在未实现的格式或 secure 条目

#### Scenario: 未验证能力

- **WHEN** 内核不支持某格式，或某规格（如 4K Main10）尚未完成实测
- **THEN** 该规格不得由硬件组件声明，应用改用软件解码

#### Scenario: 4K 帧率边界

- **WHEN** 应用播放 4K30 素材
- **THEN** RGA 路径下 `debug.rkvdec.c2.profile` 的 fps ≥ 30；若因内存布局（目标页 >4GB）或调试开关回退到 CPU 拷贝，能力/日志 MUST 表明约 25–29fps 并提供降级策略

#### Scenario: 10bit 素材

- **WHEN** 应用播放 HEVC Main10（驱动输出 NV15）素材
- **THEN** 1080p Main10 MUST 由硬件组件处理：NV15 经 RGA2 硬件 10bit unpack 为 8bit YV12，RGA 不可用时回退 CPU 解包，MUST NOT 黑屏或花屏
- **AND** 4K Main10 MUST 能播放（RGA 路径平均约 30fps），但 MUST NOT 被声明为平滑实时；超出已验证范围或 HWC 无法直出时 MUST NOT 以黑屏结束播放

### Requirement: 解码失败回退软件解码

硬件解码组件初始化失败、驱动缺失或解码过程出错时，系统 MUST 回退到软件解码器，应用 MUST 仍能完成播放。

#### Scenario: 驱动缺失

- **WHEN** 内核未提供解码设备节点
- **THEN** 硬件组件不注册，应用仍可枚举并使用软件解码器

#### Scenario: 运行期解码失败

- **WHEN** 硬件解码在运行期返回错误或超时
- **THEN** 当前解码会话失败并有明确日志，应用可重建为软件解码器继续播放

### Requirement: 硬件解码与现有软件编解码器共存

接入硬件解码 MUST NOT 改变 Codec2 的 HAL 选择方式，也 MUST NOT 导致现有软件编解码器或硬件编码器从清单中消失。

#### Scenario: 软件编解码器完整性

- **WHEN** 硬件解码器接入后查询系统编解码器
- **THEN** 软件音频、视频编解码器与 `c2.v4l2.avc.encoder` 仍完整可用

### Requirement: 解码输出使用可缓存的 DMA-BUF 内存

解码组件 MUST 从 CMA dma-buf heap 分配 CAPTURE buffer（用户态为可缓存映射），并 MUST 复用缓冲而不是每帧重新分配。真零拷贝（把 Surface 的 dmabuf 直接导入 CAPTURE）受 `vb2-dma-contig` 的物理连续性与 `sizeimage = YUV + colmv` 约束，当前不可行；组件 MUST 使用经过验证的拷贝路径并记录该限制。

#### Scenario: 输出缓冲来源

- **WHEN** 解码会话创建并开始解码
- **THEN** capture buffer 来自 CMA dma-buf heap，同一分辨率的缓冲被复用，不出现每帧 `cma_alloc`

#### Scenario: 分配失败

- **WHEN** CMA heap 不存在或分配失败
- **THEN** 组件给出明确错误日志，应用可回退软件解码，其他编解码会话不受影响

### Requirement: 解码行为符合播放器预期

解码组件 MUST 正确处理显示顺序、时间戳、动态分辨率切换、seek/flush 与流结束；输出帧 MUST 与输入帧的时间戳对应。

#### Scenario: B 帧与重排序

- **WHEN** 码流包含 B 帧或参考帧重排序
- **THEN** 输出帧按显示顺序交付，时间戳与输入对应

#### Scenario: 分辨率切换与 flush

- **WHEN** 码流中途改变分辨率，或应用执行 seek/flush
- **THEN** 组件正确重建输出缓冲并恢复解码，不出现花屏或旧帧残留

### Requirement: 解码与编码并发稳定

硬件解码 MUST 与现有硬件编码会话并发工作；任一方 MUST NOT 因另一方启动、停止或出错而中断。

#### Scenario: 投屏加播放

- **WHEN** 设备同时进行硬件编码（投屏）与硬件解码（播放）
- **THEN** 两路会话均稳定，无超时、花屏或服务重启

#### Scenario: 挂起与恢复

- **WHEN** 解码过程中系统挂起再恢复
- **THEN** 解码会话按播放器预期恢复或明确失败，不导致系统服务崩溃

### Requirement: 解码栈改动可追溯且不污染上游

内核驱动回移与 RCB 修正 MUST 以补丁序列留档；`cros-codecs` 的 HEVC V4L2 改动与 Codec2 组件 MUST 位于厂商目录或厂商补丁目录，AOSP 上游仓库 MUST NOT 提交本地修改。

#### Scenario: 上游清洁

- **WHEN** 在补丁未应用的状态检查上游仓库
- **THEN** 工作区与上游一致，可以直接 fetch / rebase

#### Scenario: 重建可复现

- **WHEN** 重新执行补丁应用或重新构建厂商组件
- **THEN** 驱动与解码组件可重复得到相同结果，重复执行不会产生重复修改
