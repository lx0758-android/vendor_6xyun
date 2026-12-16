# device/camera-stack Specification

## Purpose

定义 Orange Pi 3B 作为 Android 设备对外暴露的相机能力，使 Camera2 应用获得稳定的后置主摄预览、录像与拍照行为，并明确不支持的能力边界。

## Requirements

### Requirement: 只暴露一个后置主摄

设备 MUST 只向 Android 相机框架注册一个 internal camera，ID 为 0，朝向为后置；MUST NOT 注册前置、外接或虚拟相机。

#### Scenario: 相机列表只有后置主摄

- **WHEN** 应用或系统查询可用相机
- **THEN** 只返回 camera 0
- **AND** camera 0 的 facing 为 back

#### Scenario: 不存在的相机不可打开

- **WHEN** 应用尝试打开 camera 1 或外接相机 ID
- **THEN** 框架返回相机不存在错误，不出现空指针或服务崩溃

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

### Requirement: 拍照使用 5MP JPEG

设备 MUST 提供 2592×1944 的静态拍照能力，并以 JPEG 作为拍照输出格式。

#### Scenario: 拍摄 5MP 照片

- **WHEN** 应用触发一次拍照
- **THEN** 返回一张可正常解码的 2592×1944 JPEG
- **AND** 照片无花屏、错行或持续偏绿

#### Scenario: 拍照期间预览可恢复

- **WHEN** 拍照完成
- **THEN** 预览流恢复到拍照前的配置并继续出帧

### Requirement: 3A 行为符合固定焦距模组

设备 MUST 提供自动曝光与自动白平衡，并 MUST 将 OV5647 作为固定焦距模组处理；MUST NOT 声明可动对焦或闪光灯。

#### Scenario: 自动曝光收敛

- **WHEN** 场景亮度发生明显变化
- **THEN** 预览画面在 2 秒内完成亮度收敛，不持续过曝或欠曝

#### Scenario: 自动白平衡收敛

- **WHEN** 场景色温发生明显变化
- **THEN** 画面在 2 秒内完成白平衡收敛，不持续偏绿或偏蓝

#### Scenario: 固定焦距能力声明

- **WHEN** 应用查询对焦与闪光灯能力
- **THEN** 设备报告固定焦距、无闪光灯
- **AND** 不向应用暴露可动对焦或闪光灯控制

### Requirement: 不声明超出硬件能力的相机特性

设备 MUST NOT 声明 HDR、4K、1080p60、5MP30 或双摄能力；720p60 MUST NOT 作为基线能力暴露。

#### Scenario: 能力列表与规格一致

- **WHEN** 应用查询相机能力
- **THEN** 不包含 HDR、4K、1080p60、5MP30、双摄或 720p60 的基线声明

#### Scenario: 超出能力的请求被拒绝

- **WHEN** 应用请求 4K、1080p60 或 HDR 会话
- **THEN** 相机框架返回不支持，不建立错误配置的流

### Requirement: 相机服务可稳定反复使用

设备 MUST 在相机打开、关闭、前后台切换和异常退出后保持服务可用。

#### Scenario: 连续打开关闭

- **WHEN** 应用连续打开并关闭相机 20 次
- **THEN** 每次都能重新预览，不出现服务崩溃或相机永久占用

#### Scenario: 应用异常退出后恢复

- **WHEN** 使用相机的应用被强制结束
- **THEN** 相机资源被释放，下一次打开相机成功

### Requirement: 相机集成可观测且无策略阻断

设备 MUST 在启动后自动提供相机 provider，且相机链路、IQ 加载与设备节点访问不出现策略或权限错误。

#### Scenario: 开机后 provider 可用

- **WHEN** 系统启动完成
- **THEN** 相机 provider 已注册，`dumpsys media.camera` 可见 camera 0
- **AND** 日志中没有 IQ 文件缺失或 provider 启动失败

#### Scenario: 设备节点权限正确

- **WHEN** 相机 HAL 与 rkaiq 访问视频、media 与相关设备节点
- **THEN** 访问成功，不出现 permission denied 或 avc denied

### Requirement: 零拷贝输出无绿线

HAL 在 ISP 直写（A）与 RGA 直写（B）路径中 MUST 使用 framework buffer 的真实布局（1088 对齐高度对应的 UV 偏移），并保证拍照预览/文件、录像预览/文件画面正确无绿线。

#### Scenario: 录像零拷贝

- **WHEN** 应用在 1080p 会话开始录像（新增显式 YUV 编码流）
- **THEN** ISP 直接写入编码 YUV buffer，RGA 从该 dmabuf 写预览
- **AND** 录像预览与录像文件均无绿线，帧率不低于 29fps
