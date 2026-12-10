# kernel/video-decoder Delta

## ADDED Requirements

### Requirement: VDPU346 支持 AFBC_V2 解码输出

板级内核的解码驱动 MUST 支持 VDPU346 的 AFBC_V2 输出：H.264 与 HEVC、8bit 与 10bit
均可输出 YU08/YU10 AFBC 捕获格式。驱动 MUST 暴露该捕获格式（可用厂商 fourcc 或
V4L2 扩展），并按 vepu34x 的寄存器约定配置 `fbc_e`、AFBC header stride 与 payload
偏移；MUST 同时保留 NV12/NV15 线性输出，供不支持 AFBC 的消费者回退。

#### Scenario: AFBC 捕获

- **WHEN** 用户态在 CAPTURE 队列选择 YU08/YU10
- **THEN** 驱动配置 AFBC 输出寄存器，解码结果写入符合约定的 AFBC 布局
- **AND** 不要求用户态使用私有 ioctl

#### Scenario: 线性回退

- **WHEN** 用户态选择 NV12/NV15
- **THEN** 驱动输出线性帧，行为与未启用 AFBC 时一致

### Requirement: AFBC 输出布局与偏移可预测

驱动 MUST 按固定公式计算 AFBC 缓冲布局并拒绝尺寸不足的缓冲：header stride 为
`ALIGN(width, 64)`（兼容模式下为 `ALIGN(width, 256) | 256`）；payload 偏移为
`ALIGN(header_stride × (ver_stride + 16) / 16, 4096)`；总大小 MUST 覆盖 header 与
按位深/sub-sampling 计算的 body。驱动 MUST 向上层报告解码器写出的垂直偏移
（H.264/HEVC 为 4 行，VP9 为 0），供显示/合成补偿。

#### Scenario: 1920×1080 8bit

- **WHEN** 解码 1920×1080 H.264 到 YU08 AFBC
- **THEN** header stride 为 1920，payload 偏移按公式计算，缓冲足以容纳 header+body

#### Scenario: 尺寸不足

- **WHEN** 用户态提供的缓冲小于计算值
- **THEN** 驱动拒绝该缓冲并返回明确错误，不越界写入

#### Scenario: 垂直偏移

- **WHEN** 解码 H.264/HEVC 并输出 AFBC
- **THEN** 驱动报告 4 行垂直偏移，层/合成器按该偏移取图
