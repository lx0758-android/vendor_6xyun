# kernel/camera-stack Specification

## Purpose

定义 RK3566 板级内核中 OV5647 → MIPI D-PHY → ISP v2.1 的相机链路契约，使上层能够获得确定的分辨率、格式、帧率和错误行为。

## Requirements

### Requirement: OV5647 在 CAM1 上可被枚举

内核 MUST 在 I2C1 上以地址 0x36 枚举 OV5647，使用 2-lane MIPI，PDN 由 `GPIO2_C6` 控制，并建立 `ov5647 -> csi2-dphy -> rkisp` 的 media 拓扑。

#### Scenario: 相机拓扑可见

- **WHEN** 系统启动完成并执行 media 拓扑查询
- **THEN** 拓扑中存在 OV5647 sensor、CSI D-PHY 与 rkisp 实体
- **AND** sensor 到 D-PHY、D-PHY 到 ISP 的链路为 ENABLED

#### Scenario: sensor 缺失时不崩溃

- **WHEN** CAM1 未接摄像头或 sensor 探测失败
- **THEN** 内核记录明确的探测失败原因
- **AND** 系统继续启动，不出现 oops 或 panic

### Requirement: 相机链路使用板级 2-lane 配置

内核 MUST 按 CAM1 的物理布线使用 2 条数据 lane，链路速率 MUST NOT 超过 RK3566 的 2.5 Gbps/lane 上限。

#### Scenario: 2-lane 链路建立

- **WHEN** OV5647 以 2592×1944@15 或 1920×1080@30 出流
- **THEN** 链路以 2-lane 工作，不出现 lane 数不匹配错误

#### Scenario: 不支持的 lane 配置被拒绝

- **WHEN** 设备树声明的 lane 数与板级物理连接不一致
- **THEN** 驱动拒绝该配置并给出可定位的错误，而不是静默输出错位图像

### Requirement: ISP v2.1 输出可用图像

内核 MUST 使用 RK3566 ISP v2.1 处理 OV5647 的 RAW10 输入，并至少输出 NV12；ISP 输入分辨率 MUST NOT 超过 4096×2304。

#### Scenario: 1080p 预览出流

- **WHEN** 上层以 1920×1080 NV12 启动视频流
- **THEN** 内核持续输出 1920×1080 NV12 帧，帧率不低于 29 fps
- **AND** 不出现持续丢帧或超时

#### Scenario: 5MP 拍照出流

- **WHEN** 上层以 2592×1944 启动单帧或低帧率采集
- **THEN** 内核输出完整的 2592×1944 帧，不出现半帧、错行或花屏

#### Scenario: 超出能力的请求被收口

- **WHEN** 上层请求超过 4096×2304 或超过当前 sensor 模式的尺寸
- **THEN** 内核将尺寸协商到不超过当前 sensor 模式的合法值，或返回明确错误
- **AND** 不以请求的错误尺寸出流

### Requirement: 相机链路不具备 HDR 能力

RK3566 的 ISP21 Lite 在本产品上 MUST NOT 被描述为支持 HDR；内核 MUST NOT 因 HDR 配置缺失而阻止基础出流。

#### Scenario: 非 HDR 模式正常出流

- **WHEN** 上层以普通线性模式启动相机
- **THEN** 图像正常输出，不要求 HDR 参数或 HDR IQ 文件

#### Scenario: HDR 请求被明确拒绝

- **WHEN** 上层请求 HDR 出流
- **THEN** 链路返回不支持错误，不输出错误曝光的图像

### Requirement: 电源、时钟与复位时序可控

内核 MUST 为 OV5647 提供 25 MHz 输入时钟，并按 PDN 时序完成上电、下电与重新探测。

#### Scenario: 冷启动探测成功

- **WHEN** 设备冷启动且 CAM1 已连接
- **THEN** sensor 在首次打开相机前完成探测，I2C 通信正常

#### Scenario: 反复打开关闭不破坏链路

- **WHEN** 上层连续打开、关闭相机 20 次
- **THEN** 每次都能重新出流，不出现 I2C 超时、时钟未使能或 PDN 状态卡死

### Requirement: 流启停不导致内核异常

内核 MUST 在 STREAMON、STREAMOFF、格式切换与异常中断路径上保持稳定。

#### Scenario: 快速启停

- **WHEN** 上层在 60 秒内反复启停视频流
- **THEN** 内核不出现 oops、panic、IOMMU 页错误或 vb2 队列卡死

#### Scenario: 异常中断可恢复

- **WHEN** 链路发生一次可恢复的 MIPI/ISP 中断错误
- **THEN** 驱动记录错误并允许下一次 STREAMON 重新建立链路
- **AND** 不要求重启系统才能恢复

### Requirement: 硬件 JPEG 编码器可用

RK3566 的独立 Hantro JPEG 编码器 MUST 通过 V4L2 暴露，capture 侧支持 JPEG，output 侧支持 YUV420，且不依赖 MPP 或 libhwjpeg 用户态库。

#### Scenario: 枚举 JPEG 编码节点

- **WHEN** 系统启动完成并查询 `/dev/video*` 名称
- **THEN** 存在一个 `rockchip,rk3568-vepu-enc` 节点
- **AND** capture 侧格式包含 `JPEG`，output 侧包含 `YM12` 或 `NM12`

#### Scenario: 硬件 JPEG 可用

- **WHEN** 以 YUV420 帧送入该节点并触发编码
- **THEN** 输出 JPEG 码流
- **AND** 整个路径只使用内核驱动与 V4L2，不引入 MPP、libhwjpeg

### Requirement: ISP 使用 IOMMU 映射采集缓冲

内核 MUST 为 RK3566 ISP v2.1（`rkisp`）启用 `rkisp_mmu`，使 ISP 能通过 IOMMU 把非物理连续的采集缓冲映射为连续 IOVA 出流；`rkisp` 与 `rkisp_mmu` 的寄存器映射 MUST NOT 冲突。

#### Scenario: IOMMU 模式下正常出流

- **WHEN** 系统启用 `rkisp_mmu` 后以 1920×1080 或 2592×1944 启动视频流
- **THEN** ISP 正常输出对应尺寸 NV12 帧，1080p 帧率不低于 29fps
- **AND** `dmesg` 中不出现 IOMMU page fault 或地址映射错误

#### Scenario: 非连续缓冲可被 ISP 使用

- **WHEN** 上层把非物理连续（散页）的 dmabuf 作为 ISP 采集缓冲
- **THEN** ISP 在 IOMMU 映射下仍能正确写入完整帧，不出现错行、花屏或全零帧

#### Scenario: 关闭 IOMMU 可回退

- **WHEN** 设备树将 `rkisp_mmu` 关闭并移除 `rkisp` 的 `iommus`
- **THEN** 内核回退到 CMA 物理连续缓冲路径并仍能正常出流

### Requirement: 传感器模式切换后链路跟随

OV5647 的传感器模式切换（2592×1944@15 与 1920×1080@30）MUST 在 STREAMON 前完成，内核 MUST 按新的 sensor 格式刷新 ISP 输入/裁剪与输出路径，使切换后能正常出流且不把大分辨率 S_FMT 截断到旧尺寸。

#### Scenario: 5MP 切到 1080p

- **WHEN** 上层把 sensor 切到 1920×1080 并以 1080p 启动视频流
- **THEN** DPHY 使用 1080p 模式速率，ISP 输入/裁剪为 1920×1080，能持续出帧

#### Scenario: 1080p 切回 5MP

- **WHEN** 上层把 sensor 切回 2592×1944 并请求 2592×1944 采集
- **THEN** S_FMT 不被截断到 1920×1080，ISP 路径恢复 5MP，预览/拍照正常

### Requirement: CAPTURE DMABUF 透传平面偏移

内核 vb2 多平面 CAPTURE 队列 MUST 透传用户态 DMABUF 的 `data_offset`，使 ISP/RGA 能按 gralloc 高度对齐布局设置 UV 平面偏移。

#### Scenario: 对齐高度 buffer 直写

- **WHEN** HAL 以 `data_offset=stride*1088` 把 1080p DMABUF 排入 rkisp/RGA CAPTURE 队列
- **THEN** 驱动使用该偏移作为 NV12 UV 平面地址，输出画面无底部绿线
