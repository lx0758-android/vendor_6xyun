# Spec Delta

## ADDED Requirements

### Requirement: 多格式零拷贝直出

当显示链路支持对应格式的 overlay 时，硬件解码器 MUST 将解码输出直接写入 Surface 的
GraphicBlock，并由 VOP2 扫描上屏；MUST NOT 经过 RGA 转换或 CPU 拷贝。

输出格式 MUST 与输入匹配：

- H.264 / HEVC 8bit → NV12；
- HEVC Main10 → NV15。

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

### Requirement: 格式与布局一致性

minigbm 分配的解码输出缓冲 MUST 与 rkvdec 的 CAPTURE 格式一致，包括：

- stride（NV12 为 width；NV15 为 `ALIGN(width,4) × 5 / 4`）；
- 平面偏移（NV15 的 UV 偏移为 `stride × 驱动报告的 height`）；
- 缓冲大小（NV15 需包含 colmv 尾部空间）。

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
