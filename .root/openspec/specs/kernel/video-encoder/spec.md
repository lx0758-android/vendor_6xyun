# kernel/video-encoder Specification

## Purpose

定义 RKVENC 硬件编码器在内核侧的存在形式与能力边界：设备树必须完整描述编码硬件，驱动必须以模块交付并通过标准有状态 V4L2 接口暴露能力，编码异常不得拖垮系统。

## Requirements

### Requirement: 编码器硬件在设备树中完整描述

设备树 MUST 提供编码器节点、其 IOMMU 节点、三路时钟与复位、以及独立电源域，并使节点处于使能状态；缺少任一资源时驱动无法完成探测。

#### Scenario: 设备树审查

- **WHEN** 检查板级与 SoC 设备树
- **THEN** 编码器节点、IOMMU 节点、时钟/复位与电源域均存在且使能

#### Scenario: 资源缺失

- **WHEN** 编码器节点缺少 IOMMU、时钟或电源域
- **THEN** 驱动探测失败或编码出错，必须在评审阶段被检出

### Requirement: 编码驱动以模块交付并通过标准有状态接口暴露能力

板级内核 MUST 以模块形式提供编码驱动；驱动 MUST 使用有状态 V4L2 memory-to-memory 接口，输入为 NV12/NV12M 或 ABGR32，输出为 H.264 与 HEVC，并 MUST 支持码率、GOP 与强制关键帧控件，不得要求用户态使用 request API 或私有 ioctl。

#### Scenario: 设备节点与格式

- **WHEN** 模块加载完成
- **THEN** 存在视频设备节点，格式枚举返回 NV12/NV12M/ABGR32 与 H.264/HEVC，且不包含未实现的格式

#### Scenario: 编码控件

- **WHEN** 用户态设置码率、GOP 与强制关键帧
- **THEN** 驱动接受这些标准控件并作用于后续编码帧

#### Scenario: 排空与停止

- **WHEN** 用户态发送编码器停止命令
- **THEN** 驱动把已提交的帧编码完成并返回剩余码流，不丢失已入队数据

### Requirement: 编码器频率随负载调节

编码器 MUST 在空闲时降频、负载上升时升频；MUST NOT 固定在最高频率导致常驻高功耗。

#### Scenario: 空闲与负载

- **WHEN** 分别处于无编码任务与持续编码任务
- **THEN** 编码器工作频率随之变化，且变化过程无编码错误

### Requirement: 编码异常不影响系统可用性

编码驱动探测失败、单次编码任务出错或超时时，系统 MUST 保持可用；MUST NOT 因编码故障导致内核崩溃，用户态 MUST 能回退到软件编码。

#### Scenario: 驱动探测失败

- **WHEN** 编码驱动因资源、时钟或固件问题探测失败
- **THEN** 系统正常开机，硬件编码器不注册，软件编码仍可用

#### Scenario: 单次任务失败

- **WHEN** 单帧编码触发硬件错误或超时
- **THEN** 驱动记录明确错误并复位当前会话，后续任务仍可执行，内核不崩溃

### Requirement: 编码器与解码器互不干扰

编码器 MUST 与解码器、JPEG 编码器使用各自的电源域与 IOMMU；任一编码会话不得破坏同时进行的解码会话。

#### Scenario: 并发会话

- **WHEN** 硬件编码与硬件解码同时运行
- **THEN** 两者各自完成，互不出现超时、花屏或内核错误

### Requirement: 编码器支持 RGBA 输入并由硬件完成 RGB 到 YUV

驱动 MUST 额外声明 `V4L2_PIX_FMT_ABGR32` 单平面输入；对 RGB 输入 MUST 配置
VEPU541 的硬件 CSC（BT.601 full range → limited range）并置 `RBUV_SWAP`，
MUST NOT 为 RGB 输入设置 `ADR_SRC1/2`，色度由硬件生成。

#### Scenario: RGB 输入编码

- **WHEN** 用户态以 `ABGR32` 提交 RGBA 帧
- **THEN** 驱动按 4 字节/像素计算跨度与尺寸，输出画面与 YUV 输入路径一致

#### Scenario: 单平面尺寸

- **WHEN** vb2 请求单平面 `ABGR32` 缓冲区
- **THEN** 驱动返回 `bytesperline * height`，而不是 NV12 的 `bytesperline * height * 3 / 2`

### Requirement: HEVC 输出与参数集由驱动生成

驱动 MUST 在 capture 格式表声明 `V4L2_PIX_FMT_HEVC`，并 MUST 暴露 HEVC 的
profile/level/tier、QP、去块滤波与刷新周期控件；VPS/SPS/PPS MUST 由驱动生成
并按 VPS、SPS、PPS 的顺序输出；HEVC 的块尺寸 MUST 按 64x64 CTU 计算，重建
缓冲 MUST 包含 CMV。

驱动 MUST 对 HEVC P 帧的尺寸约束显式拒绝：可见高度不大于 64 时 MUST 返回错误，
MUST NOT 输出无法解码的码流。

#### Scenario: HEVC 格式与控制项

- **WHEN** 用户态枚举 capture 格式并查询 HEVC 控件
- **THEN** 返回 `V4L2_PIX_FMT_HEVC`，HEVC profile/level/tier/QP 控件均可设置

#### Scenario: HEVC 参数集顺序

- **WHEN** 编码首个 IDR 且用户态要求拼接参数集
- **THEN** 码流依次以 VPS、SPS、PPS、slice 起始，参数集在硬件完成后写入

#### Scenario: 过小的 P 帧

- **WHEN** HEVC 可见高度不大于 64 且提交非 IDR 帧
- **THEN** 驱动拒绝该任务并记录明确错误

### Requirement: H.264 寄存器镜像包含 slice 跨行使能

H.264 路径 MUST 写 `reg023`（`0x05c`）的 `sli_crs_en`（bit31），与参考实现一致。
缺失时色度 DC 预测在宏块行边界不连续，画面会整体偏色并逐行加重。

#### Scenario: 色度正确性

- **WHEN** 编码纯色或渐变画面
- **THEN** 输出码流的 U/V 均值接近 128，不随宏块行号漂移

### Requirement: VEPU540 支持 AFBC_V1/V2 YUV420 8bit 输入

板级内核编码驱动 MUST 支持 VEPU540 的 AFBC YUV420 8bit 输入，覆盖解码器
AFBC_V2（`YU08`）与 ISP AFBC_V1（`YV08`）。驱动 MUST 配置 `afbcd_en`、header
stride、header/body 地址与 burst size：V2 的 `ADR_SRC1` 用 header 基址，V1 用
header + payload 偏移。未验证的 YUV422、10bit、RGB AFBC MUST NOT 暴露为可用
格式，上层回退线性。AFBC 输入 MUST NOT 与 mirror/rotation 同时启用；既有
NV12/NV12M/ABGR32 行为 MUST 保持不变。

#### Scenario: AFBC_V2 解码输入

- **WHEN** 用户态把解码器输出的 `YU08` AFBC 缓冲提交到编码器
- **THEN** 驱动按 V2 的 header stride/header 基址配置源，编码正常完成
- **AND** 输出码流可正常解码，画面与源一致

#### Scenario: AFBC_V1 相机输入

- **WHEN** 用户态把 ISP/相机输出的 `YV08` AFBC 缓冲提交到编码器
- **THEN** 驱动按 V1 的 header stride 与 `header + payload` 配置源
- **AND** 输出码流可正常解码

#### Scenario: 4:2:2 / 10bit / RGB AFBC

- **WHEN** 上层请求 YUV422、10bit 或 RGB 的 AFBC 输入
- **THEN** 驱动不提供对应 V4L2 格式，编码器回退线性 NV12/NV12M/ABGR32
- **AND** 不产生把 4:2:2/10bit 当 4:2:0 编码的错误码流

#### Scenario: AFBC 与旋转冲突

- **WHEN** AFBC 输入同时要求 mirror 或 rotation
- **THEN** 驱动拒绝该组合或禁用旋转，不得输出错误码流

#### Scenario: 线性输入不变

- **WHEN** 输入是线性 NV12/NV12M 或 ABGR32
- **THEN** 编码行为与启用 AFBC 之前一致
