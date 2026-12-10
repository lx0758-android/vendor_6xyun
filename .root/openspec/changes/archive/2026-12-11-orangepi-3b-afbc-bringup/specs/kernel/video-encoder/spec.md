# kernel/video-encoder Delta

## ADDED Requirements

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
