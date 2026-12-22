# device/video-encoder Specification

## Purpose

定义硬件编码在 Android 媒体框架中的接入与回退：应用通过标准 MediaCodec 使用硬件编码器，硬件不可用时自动回退软件，能力声明必须与内核实际能力一致。

## Requirements

### Requirement: 硬件编码器通过标准 Codec2 接口注册

设备 MUST 以 Codec2 组件形式提供硬件 H.264 编码器，并 MUST 通过系统编解码器清单被 MediaCodec 枚举；组件 MUST 使用与内核驱动一致的输入格式与码流格式。

#### Scenario: 应用枚举编码器

- **WHEN** 应用查询 H.264 编码器列表
- **THEN** 列表中包含硬件编码组件，且其名称可由应用显式选择

#### Scenario: 显式选择硬件编码

- **WHEN** 应用指定硬件编码组件创建编码器
- **THEN** 组件成功创建，Surface 输入与码流输出均可用

### Requirement: 硬件 HEVC 编码器通过同一 Codec2 store 注册

设备 MUST 以 Codec2 组件 `c2.v4l2.hevc.encoder` 提供硬件 HEVC 编码，MUST 与
H.264 组件注册在同一个 AIDL store，并 MUST 通过系统编解码器清单被 MediaCodec
枚举。组件 MUST 只上报驱动实际支持的能力：`PROFILE_HEVC_MAIN`、Main Tier
`LEVEL_HEVC_MAIN_1` 到 `LEVEL_HEVC_MAIN_5_2`；MUST NOT 上报 10bit、Main Still
Picture 或其它未实现的 profile。

#### Scenario: 枚举与显式选择

- **WHEN** 应用查询 HEVC 编码器，或显式指定 `c2.v4l2.hevc.encoder`
- **THEN** 组件出现在列表中并成功创建，Surface 输入与码流输出均可用

#### Scenario: 能力声明

- **WHEN** 查看该组件的编码能力
- **THEN** profile 只有 Main，level 不超过 5.2，没有 10bit 标志

### Requirement: HEVC 参数集以 CSD 交付

组件 MUST 从首个 IDR 码流中提取 VPS、SPS、PPS，MUST 以
`C2StreamInitDataInfo` 在第一个输出 work 上交付，每个 NAL MUST 带 4 字节
起始码；MUST NOT 复用只识别 H.264 SPS/PPS 的提取路径。

#### Scenario: CSD 交付

- **WHEN** 首个 HEVC IDR 编码完成
- **THEN** 输出 work 携带包含 VPS+SPS+PPS 的 CSD，后续帧不重复交付 CSD

#### Scenario: 参数集缺失

- **WHEN** 首个 IDR 缺少 VPS、SPS 或 PPS
- **THEN** 组件报告 `C2_CORRUPTED`，不输出缺少 CSD 的码流

### Requirement: HEVC 能力边界与驱动约束一致

清单 MUST 声明 HEVC 的尺寸下限覆盖驱动的 P 帧约束（可见高度大于 64），
MUST 按 64x64 block 声明块尺寸与块率；HEVC MUST 复用 RGBA 零拷贝输入、
硬件 CSC 与参数集后置逻辑。

#### Scenario: 尺寸匹配

- **WHEN** 应用请求小于声明下限的 HEVC 编码
- **THEN** 框架在能力匹配阶段拒绝，不把任务下发到驱动

#### Scenario: 零拷贝

- **WHEN** 驱动支持 `ABGR32`
- **THEN** HEVC 路径与 H.264 一样不创建 `FormatConverter`

### Requirement: HEVC 失败不影响 H.264 与软件编码

HEVC 组件初始化或运行失败时 MUST 只影响该会话；H.264 硬件编码与软件编解码器
MUST 保持可用。

#### Scenario: HEVC 移除或失败

- **WHEN** 删除 HEVC 清单条目，或 HEVC 组件初始化失败
- **THEN** H.264 硬件编码仍能创建，应用可改用软件 HEVC 编码

### Requirement: 硬件编码不可用时回退软件

硬件编码组件初始化失败、内核驱动缺失或编码过程出错时，系统 MUST 回退到软件编码器，应用 MUST 仍能完成编码任务。

#### Scenario: 驱动缺失

- **WHEN** 内核未提供编码设备节点
- **THEN** 硬件组件不注册，应用仍可枚举并使用软件编码器

#### Scenario: 运行期编码失败

- **WHEN** 硬件编码在运行期返回错误或超时
- **THEN** 当前编码会话失败并有明确日志，应用可重建为软件编码器完成后续任务

### Requirement: 编码能力声明与实际能力一致

设备 MUST 只声明实际可用的编码格式与能力；未实现的格式、规格或硬件加速标志 MUST NOT 出现在编解码器清单中。

#### Scenario: 能力清单审查

- **WHEN** 检查系统编解码器清单
- **THEN** 硬件编码器只声明内核驱动实际支持的格式与规格

#### Scenario: 未实现的能力

- **WHEN** 内核驱动不支持某编码格式
- **THEN** 该格式不得由硬件组件声明

### Requirement: 硬件编码与现有软件编解码器共存

接入硬件编码 MUST NOT 改变 Codec2 的 HAL 选择方式，也 MUST NOT 导致现有软件编解码器从清单中消失。

#### Scenario: 软件编解码器完整性

- **WHEN** 硬件编码器接入后查询系统编解码器
- **THEN** 软件音频、视频编解码器仍然完整可用

### Requirement: 编码参数可配置以适配不同负载

硬件编码器 MUST 支持设置分辨率、帧率、码率与关键帧请求，使投屏等场景可以按带宽与延迟要求调整。

#### Scenario: 投屏参数调整

- **WHEN** 应用设置较低的分辨率、帧率与码率
- **THEN** 硬件编码器按设置输出码流，CPU 占用显著低于软件编码

### Requirement: Codec2 优先请求 RGBA 输入以避免 CPU 转换

硬件编码组件 MUST 优先请求 `ARGB` 输入；驱动声明 `ABGR32` 时 MUST 零拷贝，
MUST NOT 创建 CPU 格式转换器；驱动不支持时 MUST 回退到 NV12M/NV12 并启用
`FormatConverter`。

#### Scenario: 零拷贝

- **WHEN** 驱动支持 `ABGR32`
- **THEN** 编码组件不再创建 `FormatConverter`，HAL 编码线程 CPU 占用接近 0

#### Scenario: 回退

- **WHEN** 驱动只支持 NV12M/NV12
- **THEN** 组件回退到 NV12M 并启用 libyuv 转换，编码仍可用

### Requirement: v4l2_codec2 的本地改动以补丁交付

本设备对 `external/v4l2_codec2` 的编码改动 MUST 以补丁形式保存在
`vendor/6xyun/source/patches/`，由 `post-sync.py` 幂等应用；上游仓库 MUST NOT
提交本地修改，`repo sync` 后由 `post-sync.py` 自动重放补丁。

#### Scenario: 上游清洁

- **WHEN** 在补丁未应用的状态检查 `external/v4l2_codec2`
- **THEN** 工作区与上游一致，可以直接 fetch / rebase

#### Scenario: 补丁应用

- **WHEN** 执行 `source build/envsetup.sh` 或 `repo sync`
- **THEN** 补丁自动应用；重复执行不会重复修改

### Requirement: 编码尺寸上限来自驱动的运行时能力

编码器清单的 `size` 上限 MUST 来自驱动 probe 时按 VERSION 寄存器推导的实际上限
（`pic_size=0` → 4096×2304，`pic_size=1` → 1920×1088）；对应的
`blocks-per-second` MUST 按同一尺寸与 `block-size` 重算，两者 MUST 同时放开。
4K 帧率 MUST 以“不并发播放视频的动态界面 `screenrecord`”实测可持续值为准
（本机 4K 动态录屏约 30fps）；录屏同时播放视频时两者共享 GPU 合成与内存带宽
导致的降帧（约 17–18fps）MUST 作为资源竞争记录，MUST NOT 当作编码器能力上限。

MUST NOT 声明未实测的帧率组合（例如 4096×2304@60）；4K 声明的帧率 MUST
取实测可持续值。

#### Scenario: 硬件支持 4K 且实测通过

- **WHEN** 驱动上报 `pic_size=0`，且不并发播放视频的 4096×2304 动态录屏画面完整、稳定性与温度正常，实测可持续 30fps
- **THEN** 清单声明 `size` 上限 4096×2304
- **AND** `blocks-per-second` 按实测可持续帧率 4096×2304@30 计算
  （H.264 1105920、HEVC 69120）
- **AND** 应用请求 4K@30 编码时不被 MediaCodecList 过滤

#### Scenario: 实测帧率低于目标

- **WHEN** 4K 录制达不到 30fps（排除并发播放视频造成的共享带宽降帧），但画面完整、稳定性与温度正常
- **THEN** 清单按实测可持续帧率降级声明，MUST NOT 继续声明 30fps
- **AND** 文档记录实测帧率、单帧耗时与降级原因

#### Scenario: 4K 不可用

- **WHEN** 4K 录制画面错误，或稳定性、温度不满足验收指标
- **THEN** 清单保持 1080p 上限
- **AND** 文档记录“硬件通路存在但不可用”及实测数据

#### Scenario: 尺寸与块率一致

- **WHEN** 修改任一档尺寸上限
- **THEN** 同一组件对应的 `blocks-per-second` 一并按 `block-size` 重算
- **AND** 不得出现“尺寸放大、块率没变”导致框架继续过滤请求的情况

### Requirement: 硬件编码器支持 AFBC 输入

当输入已经是 AFBC 压缩的缓冲时（解码器输出的 YUV420 8bit、相机/ISP 的
YUV420 8bit AFBC_V1，或未来经实测支持的格式），硬件编码组件 MUST 能把该缓冲
直接提交给编码器，MUST NOT 先做 CPU 解压或整帧拷贝。MUST 只对驱动实际支持的
AFBC 格式/布局启用该路径；YUV422、10bit、RGB AFBC 未验证时 MUST 回退到线性
输入（NV12/NV12M/ABGR32）并记录原因。AFBC 输入的 header stride、payload 偏移、
平面数及垂直偏移 MUST 与生产者一致。

#### Scenario: 相机 AFBC_V1 4:2:0 编码

- **WHEN** 相机以 AFBC_V1 输出 YUV420 8bit 帧并交给硬件编码器
- **THEN** 编码器直接消费该 AFBC 输入，不经过 CPU 解压
- **AND** 输出码流可正常解码

#### Scenario: 相机 4:2:2 / 10bit AFBC

- **WHEN** 相机以 AFBC_V1 输出 YUYV/Y210 或 10bit 帧
- **THEN** 当前编码器回退到线性 YUV420 路径（HEVC/H.264 SPS 仍固定 4:2:0）
- **AND** 不把 4:2:2/10bit 当 4:2:0 编码

#### Scenario: 解码到编码零拷贝

- **WHEN** 转码场景把解码器输出的 AFBC YUV420 缓冲交给硬件编码器
- **THEN** 编码器直接消费该缓冲，输入侧不出现 CPU 解压或整帧拷贝
- **AND** 输出码流可正常解码

#### Scenario: 不支持的 AFBC 输入

- **WHEN** 输入 AFBC 格式/布局不被编码器支持
- **THEN** 组件回退到线性 NV12/NV12M 路径，编码任务不失败

#### Scenario: 录屏 RGBA AFBC 编码

- **WHEN** 录屏的客户端合成目标是 RGBA AFBC，且驱动支持 RGB AFBC 输入
- **THEN** 编码器直接消费该缓冲；驱动不支持时回退到线性 RGBA 并记录原因

#### Scenario: RGBA 输入路径不变

- **WHEN** 应用以 RGBA 作为编码输入
- **THEN** 仍走既有的 RGBA 零拷贝/硬件 CSC 路径，不受 AFBC 改动影响
