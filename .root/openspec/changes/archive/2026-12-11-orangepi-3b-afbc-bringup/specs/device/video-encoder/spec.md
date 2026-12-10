# device/video-encoder Delta

## ADDED Requirements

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
