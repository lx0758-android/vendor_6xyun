# Spec Delta

## MODIFIED Requirements

### Requirement: 预览使用 1080p NV12，兼容 5MP ZSL

设备 MUST 提供 1920×1080 NV12 预览。OV5647 的 2592×1944 模式上限为 15fps；当应用同时请求 5MP YUV（AOSP Camera2 ZSL 路径）时，预览约为 15fps，但 MUST 保持完整 FOV（RGA 缩放，而非中心裁剪）。仅请求 1080p 输出时，设备 MUST 以 1080p 模式出流并达到 30fps。

#### Scenario: 默认预览（5MP ZSL）

- **WHEN** 应用同时请求 2592×1944 YUV 与 1920×1080 预览
- **THEN** 预览为 1920×1080 NV12，约 15fps，FOV 完整

#### Scenario: 仅 1080p 流

- **WHEN** 应用只配置 1080p 输出（如录像或非 ZSL 会话）
- **THEN** 相机 HAL 以 1080p 模式出流，实测帧率不低于 29fps
- **AND** 设备已显式声明 1080p30 能力

#### Scenario: ZSL 预览不声明 30fps

- **WHEN** 应用处于 5MP ZSL 会话
- **THEN** 预览约 15fps，且不以 30fps 作为该会话的承诺帧率


## ADDED Requirements

### Requirement: 零拷贝输出无绿线

HAL 在 ISP 直写（A）与 RGA 直写（B）路径中 MUST 使用 framework buffer 的真实布局（1088 对齐高度对应的 UV 偏移），并保证拍照预览/文件、录像预览/文件画面正确无绿线。

#### Scenario: 录像零拷贝

- **WHEN** 应用在 1080p 会话开始录像（新增显式 YUV 编码流）
- **THEN** ISP 直接写入编码 YUV buffer，RGA 从该 dmabuf 写预览
- **AND** 录像预览与录像文件均无绿线，帧率不低于 29fps
