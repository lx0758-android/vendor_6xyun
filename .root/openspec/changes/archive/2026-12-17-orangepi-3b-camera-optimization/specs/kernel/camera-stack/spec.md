# Spec Delta

## ADDED Requirements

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
