# device/video-decoder Delta

## MODIFIED Requirements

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

## ADDED Requirements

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
