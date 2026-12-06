# Proposal

## Why

`orangepi-3b-decode-bringup` 已经交付 NV15 → RGA2 → YV12 的 10bit 解码路径，但 4K
Main10 只有平均约 30fps、单帧尖峰 46–50ms，观看抖动；8bit 4K 也要多一次 RGA 搬运。
瓶颈不在解码器，而在“把解码结果再搬一次”的图形路径。

RK3566 的 VOP2 Esmart 平面原生支持：

- `DRM_FORMAT_NV12 → VOP2_FMT_YUV420SP`（8bit）
- `DRM_FORMAT_NV15 → VOP2_FMT_YUV420SP_10`（10bit）

因此目标不是只优化 HEVC Main10，而是让 **所有硬件能解的编码/位深都尽量零拷贝直出**：
解码器直接写 Surface 的 GraphicBlock，由 VOP2 扫描，不再经过 RGA/CPU。这样同时解决：

- 4K HEVC Main10 的 RGA 尖峰；
- 4K H.264 / HEVC 8bit 的额外搬运；
- 1080p 各格式的一致数据路径；
- 未来更高码率/分辨率内容的扩展性。

2026-12-05～06 已用独立 KMS 探针和 Codec2 播放验证：

- 3840×2160 NV15 能由 VOP2 缩放扫描到 800×480，布局正确；
- 解码器可以把 minigbm 分配的 GEM dma-buf 直接作为 CAPTURE；
- H.264 / HEVC 8bit 的 NV12 直出已能正常播放；
- HEVC Main10 的 NV15 直出链路已打通，但 HWC 仍全 CLIENT 合成，画面仍有异常，
  是当前未完成项。

结论：直出方向成立，但需要同时解决 **格式/布局、C2 外部缓冲生命周期、HWC 合成策略**
三类问题，不能只改解码器。

## What Changes

- **minigbm / gralloc**：启用真实 rockchip 后端；注册 NV15 与 NV12 所需的格式/usage；
  修正 NV15 的 stride、UV 偏移与 dma-buf 高度；为跨进程导入的 GEM 使用标准
  `DRM_IOCTL_MODE_MAP_DUMB` 映射；
- **内核**：补回 Rockchip `GEM_CREATE` ioctl，使 minigbm 能按任意 size 创建 GEM
  （NV15 需要 5/4 stride + colmv）；
- **Codec2**：按编码/位深拆分组件：
  - H.264 / HEVC 8bit → `HAL_PIXEL_FORMAT_YCbCr_420_888`（NV12）
  - HEVC Main10 → `0x15F`（NV15）
  解码器 CAPTURE 直接使用 Surface GraphicBlock 的 dma-buf（外部缓冲池），并处理
  DPB/token 生命周期；
- **CCodec / Surface / HWC**：验证输出格式透传、BufferQueue 分配与 HWC 合成；
  当前 HWC 仍全 CLIENT，需要后续让视频层走 VOP2 primary/overlay；
- **回退策略**：HWC 无法 overlay、外部分配失败或格式协商失败时，回退现有
  RGA/CPU 路径；回退路径目前仍需修复；
- **调试开关**：`debug.rkvdec.c2.direct`，默认开启。

## Capabilities

### New Capabilities

- `device/video-decoder`：新增“多格式零拷贝直出”能力要求，包括 NV12/NV15 输出、
  Surface CAPTURE、HWC overlay、DPB 生命周期与回退。

### Modified Capabilities

（无；现有 RGA 10bit 路径保留为回退，不在本变更内修改其契约）

## Impact

- **图形栈**：`external/minigbm`（rockchip 后端、格式映射、gralloc4 描述、
  mapping）、`external/drm_hwcomposer`（plane/合成策略）、SurfaceFlinger 验证；
- **Codec2**：`vendor/6xyun/source/hardware/media/codec2/rkvdec` 的组件拆分、
  输出格式、CAPTURE 缓冲来源与生命周期；
- **内核**：新增 `ROCKCHIP_GEM_CREATE` / `GEM_MAP_OFFSET` ioctl；VOP2 无需改动；
- **测试资产**：`source/hardware/display/test/nv15_scanout_test`、
  `nv15_decode_scanout_test`，只在 debug 构建安装。

## Non-goals

- 不做 HDR/HDR10 元数据、色调映射或 10bit 之外的色彩管理；
- 不改动 secure decode；
- 不在本变更内继续优化 RGA 的 4K 10bit 平均耗时；
- 不支持 NV15 的 GPU 合成回退（若 HWC 需要 GPU 合成，必须回退 RGA 路径）。
