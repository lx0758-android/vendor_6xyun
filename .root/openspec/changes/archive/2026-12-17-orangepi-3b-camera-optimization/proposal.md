# Proposal

## Why

上一轮相机适配（`2026-12-14-orangepi-3b-camera-isp-bringup`）把 OV5647 + RK3566 ISP v2.1 的预览、拍照、录像闭环做通了，但验收时明确留下两处缺口：默认请求帧率被写死 15fps、1080p-only 会话的 30fps 从未验证声明；同时 `rkisp` IOMMU 首轮关闭、采集走 CMA 物理连续 + 每帧 CPU 拷贝，既占 512MB CMA 又有冗余拷贝。本变更在保持 5MP ZSL 拍照能力的前提下，补齐帧率声明、减少数据拷贝、并开启 IOMMU 为后续零拷贝与 CMA 收敛打基础。

## What Changes

- **默认帧率请求修正**：相机会话默认请求的 `AE_TARGET_FPS_RANGE` 不再写死 `15-15`，按采集尺寸/模板给出 30fps（1080p-only/录像）或 15fps（5MP ZSL）。
- **1080p-only 30fps 声明与验证**：确认仅 1080p 流会话达到 ≥29fps，并在规格中显式声明；5MP ZSL 预览仍为 15fps 并注明物理原因。
- **传感器模式随会话切换**：HAL 通过 ov5647 subdev 在 2592×1944@15 与 1920×1080@30 间切换，rkisp 在开流/格式设置前刷新 pipeline，rkaiq server 按实际 sensor 分辨率重新 prepare 并按模式固定 30/15fps。
- **RGA DMABUF 直读**：5MP→1080p 路径中 RGA 直接读取 ISP 的 CMA 缓冲（导出 dmabuf），并把 RGA 输出直接写入 framework buffer，去掉 CPU 拷贝；布局不匹配时回退 CPU。
- **rkisp IOMMU**：修复 `rkisp` 与 `rkisp_mmu` 的寄存器地址重叠，移植 `rockchip_iommu_*` 扩展，启用 `rkisp_mmu` 与 `iommus`，ISP 走 IOMMU 映射路径，并用 `GFP_DMA32` 保证页表地址可被 IOMMU 访问。
- **ISP 零拷贝直写（A）+ RGA 直写（B）**：framework dmabuf 直接进入 ISP CAPTURE 队列，vb2 透传 `data_offset` 支持 gralloc 对齐高度 UV 偏移；录像时 ISP 直写编码 YUV 流、RGA 从该 dmabuf 写预览；采集线程预取 3 个 direct buffer 保持 30fps；默认开启（`debug.6xyun.camera.isp_direct=true`）。
- **CMA 收敛与文档修正**：移除 cmdline `cma=512M`，使用内核默认 16 MiB，并在 `BoardConfig.mk` 注释说明相机/JPEG/解码各消费者。
- **明确不交付**：默认 ZSL 预览 30fps（P7）——OV5647 无 5MP30 模式，物理不可达；运行时切模式需改闭源 rkaiq server，另行评估。

## Capabilities

### New Capabilities

<!-- 无：本变更只修改既有相机能力契约，不引入新能力。 -->

### Modified Capabilities

- `device/camera-stack`: 补充「仅 1080p 流」场景的 1080p30 显式声明与验证；明确 5MP ZSL 预览 15fps 为硬件上限。
- `kernel/camera-stack`: 增加 `rkisp` 通过 IOMMU 映射出流、及缓冲区零拷贝/非连续地址的契约与验收场景。

## Impact

- **HAL**：`vendor/6xyun/source/hardware/camera/hal/`（`device/CameraDevice.*`、`device/CameraDeviceSession.*`、`hw/RkispCamera.*`、`hw/RgaConverter.*`）。
- **内核补丁**：`vendor/6xyun/source/patches/kernel/camera-isp-v21/`（iommu 头、rkisp、DTS、IOMMU 扩展、pipeline 刷新、RGA/vb2 `data_offset`）。
- **产品配置**：`vendor/6xyun/product/orangepi_3b/BoardConfig.mk`（CMA 注释与取值）。
- **验证**：真机帧率、CPU 占用、IOMMU page fault、CMA 占用与回退。
