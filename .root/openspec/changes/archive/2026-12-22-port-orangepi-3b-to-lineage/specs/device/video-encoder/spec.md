# Spec Delta

## MODIFIED Requirements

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
