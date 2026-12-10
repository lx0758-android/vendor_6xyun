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

清单 MUST 只声明实测稳定的格式与规格：H.264、HEVC（含 1080p HEVC Main10）；尺寸与等级不超过内核声明上限；MUST NOT 声明 VP9、AV1、secure 解码或未验证的 10bit 规格。能力声明 MUST 反映实际帧率边界与依赖的搬运路径：1080p 稳定 30fps（Main10 走 RGA2 10bit unpack，实测 30fps）；4K 8bit 在 RGA 直写 + 异步拷贝路径下实测 30fps（H.264/HEVC），回退到 CPU 拷贝时约 25–29fps；4K Main10 经 RGA2 平均约 30fps，但单帧尖峰 45–50ms、观看抖动，MUST NOT 声明为平滑 4K 实时，应用需要平滑 4K Main10 时 SHOULD 使用零拷贝直出路径（NV12/NV15，另见 `orangepi-3b-video-direct-scanout`）或降级到 ≤1080p。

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

### Requirement: 多格式零拷贝直出

当显示链路支持对应格式的 overlay 时，硬件解码器 MUST 将解码输出直接写入 Surface 的
GraphicBlock，并由 VOP2 扫描上屏；MUST NOT 经过 RGA 转换或 CPU 拷贝。

输出格式 MUST 与输入及显示能力匹配：

- H.264 / HEVC 8bit → NV12（线性）或 YU08（AFBC）；
- HEVC Main10 → NV15（线性）或 YU10（AFBC）。

选择 AFBC 时 MUST 由支持 AFBC 的显示平面直接扫描，或由可采样 YUV AFBC 的 GPU
合成；解码器报告的垂直偏移 MUST 被补偿。

#### Scenario: 8bit 直出

- **WHEN** 应用播放 H.264 或 HEVC 8bit
- **THEN** 解码器的 CAPTURE 缓冲与 Surface 的 GraphicBlock 是同一 dma-buf
- **AND** 路径为 NV12 → VOP2，不出现 RGA `wait`/`copy`

#### Scenario: Main10 直出

- **WHEN** 应用播放 HEVC Main10
- **THEN** 解码器的 CAPTURE 缓冲与 Surface 的 GraphicBlock 是同一 dma-buf
- **AND** 缓冲格式为 NV15，stride/UV 偏移与解码器一致

#### Scenario: 组件选择

- **WHEN** 应用按 profile 选择解码器
- **THEN** H.264、HEVC 8bit、HEVC Main10 分别命中声明对应输出格式的组件
- **AND** 不得把 NV12 数据当作 NV15，或反之

#### Scenario: AFBC 8bit 直出

- **WHEN** 应用请求 AFBC 输出并播放 H.264/HEVC 8bit
- **THEN** 解码 CAPTURE 与 Surface 共用一块 YU08 AFBC 缓冲
- **AND** 该缓冲由 Cluster 平面直接扫描或由 GPU 采样，不经过 CPU 解压

#### Scenario: AFBC 垂直偏移补偿

- **WHEN** 解码器对 H.264/HEVC 报告非零的垂直偏移（4 行）
- **THEN** 合成/显示使用该偏移取图，画面顶部不出现灰线或错位

### Requirement: 格式与布局一致性

minigbm 分配的解码输出缓冲 MUST 与 rkvdec 的 CAPTURE 格式一致，包括：

- stride（NV12 为 width；NV15 为 `ALIGN(width,4) × 5 / 4`）；
- 平面偏移（NV15 的 UV 偏移为 `stride × 驱动报告的 height`）；
- 缓冲大小（NV15 需包含 colmv 尾部空间）；
- AFBC（YU08/YU10）的 header stride、payload 偏移与 modifier。

传给 videobuf2 的 dma-buf length MUST 使用 dma-buf 的真实大小，MUST NOT 使用带
分配余量的提示值。

#### Scenario: NV15 4K 布局

- **WHEN** 解码 3840×2160 HEVC Main10
- **THEN** minigbm 的 stride 为 4800、UV 偏移为 4800×2160
- **AND** 画面无重影、无错位、无 128 像素块异常

#### Scenario: 跨进程导入

- **WHEN** C2/mapper/system_server 在不同进程中导入同一 GEM
- **THEN** CPU lock/mmap 必须成功
- **AND** 不得因 mapping 失败导致 C2 拷贝失败或 system_server 崩溃

#### Scenario: YU08 AFBC 布局

- **WHEN** 解码器以 YU08 AFBC 输出一帧 1920×1080
- **THEN** 缓冲 modifier 为 16x16｜SPARSE（不带 YTR/SPLIT）
- **AND** header stride 为 `ALIGN(1920,64)=1920`，payload 偏移符合
  `ALIGN(header_stride × (ver_stride+16) / 16, 4096)`
- **AND** CPU 不可直接映射，GPU/显示按该布局消费

### Requirement: HWC 合成策略

HWC MUST 在可以 overlay 时把视频层标记为 DEVICE 合成；MUST NOT 让 GPU/客户端合成
NV15 层。

#### Scenario: HWC 无法 overlay

- **WHEN** 显示链路拒绝 NV15/NV12 overlay，或 UI 叠加导致没有可用平面
- **THEN** 系统 MUST 回退到 RGA/CPU 路径并标记原因
- **AND** 应用 MUST 仍能完成播放，MUST NOT 黑屏或花屏

#### Scenario: 平面拓扑限制

- **WHEN** 当前 VP 只有一个线性 primary 平面
- **THEN** 全屏视频优先使用该平面直出
- **AND** 有 UI 叠加时不得把 NV15 交给客户端合成

### Requirement: 直出能力声明与实测一致

能力声明 MUST 区分编码、位深、分辨率与实际路径（直出/回退）。未验证的组合
MUST NOT 出现在能力清单中。

#### Scenario: 能力清单审查

- **WHEN** 检查 4K H.264 / HEVC 8bit / HEVC Main10 的能力声明
- **THEN** 声明与当前实际使用的路径一致
- **AND** HWC 仍全 CLIENT 时不得把 Main10 描述为“已直出验收”

### Requirement: 直出性能可观测

直出路径 MUST 提供可开关的性能统计（`debug.rkvdec.c2.profile`），至少包含：

- 实测帧率（fps）；
- 码流提交耗时（`submit`）与事件泵耗时（`pump`）；
- 取帧耗时（`next`）与驱动侧硬件等待（`wait`）；
- 从提交 work 到交付 Surface 块的端到端时延（平均值与最大值）。

说明：shim 在 `rkvdec_queue` 内推进解码并把完成帧放进 ready 队列，因此直出路径的
`next`/`wait` 通常接近 0，吞吐要看 `fps` 与 `submit`/`pump`。

#### Scenario: 采集直出指标

- **WHEN** 打开 `debug.rkvdec.c2.profile` 并播放视频
- **THEN** 每 60 帧输出一行 `profile direct` 统计（含 fps/submit/pump/next/wait/latency）
- **AND** 统计中 MUST NOT 出现 RGA 相关字段（直出路径不经过 RGA）

### Requirement: 验收指标

各编码/位深组合在直出路径下的验收 MUST 同时给出帧率与时延，不得只报“能播放”。

#### Scenario: 4K Main10 验收

- **WHEN** 全屏播放 4K HEVC Main10
- **THEN** 稳定态帧率达到源帧率（30fps）
- **AND** 记录 `submit`、`pump`、`next`、`wait` 与端到端时延的平均值和最大值
- **AND** 画面正确、无冻结

### Requirement: 等待必须事件驱动

解码器等待硬件完成 MUST 使用事件驱动（`poll`/fence/中断），MUST NOT 使用
固定或指数退避的 `sleep` 轮询；退避粒度会直接变成每帧延迟。

#### Scenario: 4K Main10 取帧

- **WHEN** `rkvdec_next_frame` 等待 CAPTURE 完成
- **THEN** 从 DQBUF 到返回的等待 MUST 由 `poll(POLLIN)` 唤醒
- **AND** 单帧 `pump` 时间不得随退避序列（1/2/4ms）抖动

### Requirement: AFBC 解码输出可被 GPU 与显示消费

AFBC 解码输出 MUST 能同时满足两类消费者：VOP2 的 AFBC 平面直接扫描，以及
Panfrost 通过 EGL 导入后作为 YUV AFBC 纹理采样。任一消费者在该平台不可用时，
解码组件 MUST 回退到线性 NV12/NV15，MUST NOT 输出无法被消费的缓冲。

#### Scenario: VOP2 直接扫描

- **WHEN** 解码输出 YU08/YU10 AFBC 且 HWC 选择 Cluster 平面
- **THEN** 画面正常，`vop2/summary` 显示 `[AFBC]`

#### Scenario: GPU 采样

- **WHEN** 视频需要 GPU 合成/缩放
- **THEN** Panfrost 把 YU08/YU10 AFBC 缓冲作为纹理采样，颜色与线性路径一致

#### Scenario: 消费者不可用

- **WHEN** 当前平台不支持 YUV AFBC 扫描或 GPU 采样
- **THEN** 解码组件改用 NV12/NV15 线性输出，播放不中断
