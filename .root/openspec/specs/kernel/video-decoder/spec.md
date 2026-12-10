# kernel/video-decoder Specification

## Purpose

定义 RK3566 VDPU346（rkvdec2）硬件解码器在内核侧的存在形式与能力边界：设备树完整描述解码硬件，驱动以主线 stateless V4L2 接口交付，RCB 与能力声明必须与硬件一致，解码异常不得拖垮系统。

## Requirements

### Requirement: 解码器硬件在设备树中完整描述

设备树 MUST 提供 VDPU346 解码节点、其 SRAM、IOMMU、时钟与复位、以及独立电源域，并使节点处于使能状态；缺少任一资源时驱动无法完成探测。

#### Scenario: 设备树审查

- **WHEN** 检查 SoC 与板级设备树
- **THEN** 解码节点、SRAM、IOMMU、时钟/复位与电源域均存在且使能

#### Scenario: 资源缺失

- **WHEN** 解码节点缺少 SRAM、IOMMU、时钟或电源域
- **THEN** 驱动探测失败或解码出错，必须在评审阶段被检出

### Requirement: 驱动以 stateless V4L2 接口交付

板级内核 MUST 以模块形式提供解码驱动，MUST 使用 V4L2 stateless memory-to-memory 接口与 Request API；输入 MUST 为 `H264_SLICE`/`HEVC_SLICE`，输出 MUST 为 `NV12`（10bit 为 `NV15`），MUST NOT 要求用户态使用私有 ioctl。

#### Scenario: 设备节点与格式

- **WHEN** 模块加载完成
- **THEN** 存在视频设备节点，格式枚举返回 H.264/HEVC 与 NV12/NV15，且支持 Request API

#### Scenario: 请求与排空

- **WHEN** 用户态按帧提交请求并发送排空命令
- **THEN** 驱动按显示顺序返回全部已解码帧，不丢失已入队数据

### Requirement: RCB 尺寸与 VDPU346 硬件一致

驱动 MUST 按 RK3568 TRM §10.4.8 表 10-9 的尺寸配置 VDPU346 的 RCB，MUST NOT 直接复用 VDPU381 的 RCB 尺寸；表 10-9 未使用的 `intrar`、`transdc`、`strmdr` 槽位 MAY 保留父代尺寸，但 MUST NOT 被当作有效缓冲依赖。

#### Scenario: 4K 长时间解码

- **WHEN** 连续解码 4K H.264 或 HEVC 码流
- **THEN** 画面无花屏、无错位，长时间运行不出现硬件错误

#### Scenario: RCB 配置审查

- **WHEN** 对照 RK3568 TRM 的表 10-9 检查驱动配置
- **THEN** 每个被硬件使用的 RCB 尺寸与 TRM 一致，未使用的槽位有明确注释说明

### Requirement: 读缓存与时钟配置

驱动 MUST 在每次 H.264/HEVC 解码前配置并清空三个读缓存；设备树 MUST 为解码器提供不低于 400 MHz 的 AXI/core/CABAC 时钟。

#### Scenario: 无花屏输出

- **WHEN** 解码需要读缓存参与的重叠/加权预测码流
- **THEN** 输出与参考解码器一致，不出现块状错误

### Requirement: 解码能力声明与实际硬件一致

驱动 MUST 只上报 VDPU346 实际支持的能力：H.264 最高 4096x2304、L5.1；HEVC Main/Main10 最高 4096x2304、L5.1；MUST NOT 上报 VP9、AV1、AVS2 或超出范围的尺寸与等级。

#### Scenario: 能力枚举

- **WHEN** 用户态枚举解码格式与控件范围
- **THEN** 只返回 H.264 与 HEVC，尺寸与等级不超过声明上限

#### Scenario: 超范围请求

- **WHEN** 用户态请求超范围的分辨率或 profile
- **THEN** 驱动拒绝该请求并返回明确错误，不进入硬件解码

### Requirement: 解码模块随板级内核交付

驱动 MUST 以模块形式交付并满足 mixed build 约束；其依赖模块 MUST 按顺序加载，缺失的 GKI 符号 MUST 通过板级符号白名单补齐，MUST NOT 修改 GKI 基线。

#### Scenario: 模块加载

- **WHEN** 系统启动并加载板级模块
- **THEN** 依赖模块先于解码模块加载，解码设备节点可用，无未解析符号

#### Scenario: 符号白名单

- **WHEN** 构建期检测到未导出的符号
- **THEN** 符号被加入板级白名单并重建成功，GKI 公共符号不受影响

### Requirement: 解码异常不影响系统可用性

驱动探测失败、单次解码错误或硬件超时时，系统 MUST 保持可用；MUST NOT 因解码故障导致内核崩溃，用户态 MUST 能回退到软件解码。

#### Scenario: 驱动探测失败

- **WHEN** 解码驱动因资源、时钟或固件问题探测失败
- **THEN** 系统正常开机，硬件解码器不注册，软件解码仍可用

#### Scenario: 单次解码失败

- **WHEN** 某帧触发硬件错误或超时
- **THEN** 驱动记录明确错误并复位当前会话，后续任务仍可执行，内核不崩溃

### Requirement: 解码器与编码器互不干扰

解码器 MUST 与 RKVENC 编码器使用各自的电源域与 IOMMU；任一解码会话 MUST NOT 破坏同时进行的编码会话。

#### Scenario: 并发会话

- **WHEN** 硬件解码与硬件编码同时运行
- **THEN** 两者各自完成，互不出现超时、花屏或内核错误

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
