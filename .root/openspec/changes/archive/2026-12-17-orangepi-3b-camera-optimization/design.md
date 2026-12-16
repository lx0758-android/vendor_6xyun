# Design

## Context

见 `proposal.md - Why`。当前实现状态与约束（均为代码实证）：

- HAL 采集尺寸取「非 BLOB 流里面积最大者」（`hal/hw/RkispCamera.cpp:120-144`）：ZSL 下为 5MP，1080p-only 下为 1080p。
- 默认请求把 `AE_TARGET_FPS_RANGE` 写死 `15-15`（`hal/device/CameraDevice.cpp:488`）；1080p 的 `minFrameDuration` 已按 33ms 声明（`CameraDevice.cpp:222-234`）。
- 5MP→1080p 路径现状为「ISP CMA → CPU 拷入 RGA 输出 → RGA 缩放 → CPU 拷入 framework buffer」两次拷贝（`hal/hw/RgaConverter.cpp:305`、`hal/hw/RkispCamera.cpp:295`）。
- ISP 驱动已支持 `VB2_MMAP | VB2_USERPTR | VB2_DMABUF`（`kernel/common/.../isp/capture_v21.c:1840`），但取址按平面只取首个 sg 段地址并靠偏移推算（`capture_v21.c:1480-1498`）→ 要求整帧物理连续，除非有 IOMMU。
- `rkisp` 与 `rkisp_mmu@fdff1a00` 的寄存器区间重叠，`rkisp_mmu` 当前 `status="disabled"`，`rkisp` 无 `iommus`（`patches/kernel/camera-isp-v21/0006-...patch:87-96`）；`rockchip_iommu_*` 被 `#if 0` 走 inline fallback（`0002-...patch:193`）。
- 512MB CMA 由 cmdline `cma=512M`（`product/orangepi_3b/BoardConfig.mk:204-211`）提供：解码（`default_cma_region`，direct 失败时回退）与相机 ISP（`cma_alloc`）共享。
- OV5647 模式表只有 2592×1944@15、1920×1080@30、1296×972@45、640×480@90，无 5MP30（`kernel-6.18/common/drivers/media/i2c/ov5647.c:520-630`）。
- rkaiq server 以固定宽高初始化（`rkisp_3A_server.cpp:67-68`，启动仅 `--silent`），订阅 ISP 私有 START/STOP 事件并在停流后 deinit/re-init（`:538-553`）；停流重配存在「HAL 先 STREAMON、rkaiq 未就绪」竞态（`RkispCamera.cpp:183`）。

## Goals / Non-Goals

**Goals:**

- 1080p-only 会话真实达到 30fps 并显式声明；默认请求帧率不再把录像/1080p 路径拖到 15fps。
- 减少 5MP→1080p 路径的一次 CPU 拷贝（RGA DMABUF 直读）。
- 打开 `rkisp_mmu`，让 ISP 支持非连续 buffer 映射，并为 ISP 直写 framework buffer（零拷贝）与 CMA 收敛铺路。

**Non-Goals:**

- 不实现 ZSL 默认预览 30fps（见 D7）。
- 不改闭源 rkaiq server 的分辨率/重配逻辑。
- 不实现 4K/1080p60/HDR/双摄，不改 AOSP 上游相机框架。

## Decisions

### D1：默认帧率按采集尺寸/模板给出

`constructDefaultRequestSettingsImpl` 增加「当前采集尺寸」入参，由 `CameraDeviceSession::configureStreams` 在 `mCamera.configure()` 成功后传入。`VIDEO_RECORD` 模板或 1080p-only 采集给 `AE_TARGET_FPS_RANGE=(30,30)`，5MP ZSL 给 `(15,15)`。

- 备选：把 fps range 放进静态 `getCameraCharacteristics`——不可行，静态能力无会话上下文，且 5MP/1080p 两档需要会话内区分。
- 理由：不污染静态能力、按会话实际采集能力给值。

### D2：1080p30 只在 1080p-only 会话声明

保留 D14 的取舍：ZSL 仍以 5MP 采集保证拍照；1080p30 作为「仅 1080p 流」的能力验证并写入 `device/camera-stack`。ZSL 下预览 15fps 明确标注为硬件上限（OV5647 无 5MP30）。

### D3：RGA 改 DMABUF 直读 ISP 缓冲（不含 IOMMU 也能做）

ISP capture 缓冲用 `VIDIOC_EXPBUF` 导出 dmabuf，RGA M2M 的 OUTPUT 队列改用 `V4L2_MEMORY_DMABUF` 入队，去掉 `RgaConverter.cpp:305` 的 `copyNv12`。RGA capture 侧输出仍拷贝到 framework buffer（见 D5 才消除）。

- 前提：ISP 缓冲物理连续（CMA），RGA 无 IOMMU，但双方都是连续缓冲，DMABUF 导入成立。
- 风险控制：`VIDIOC_EXPBUF` 或 DMABUF 入队失败时回退到现有 MMAP+拷贝路径。

### D4：开启 rkisp IOMMU（四步）

1. **地址重叠无需改 reg**：ISP v2.1 寄存器窗口 0..0x6000（`RKISP_ISP_SW_REG_SIZE`）内确实包含 MMU 区间（`hw.c` 批量写时跳过 `0x19b8 < off < 0x1c00`，即含 `0x1a00`）。驱动对 `devm_ioremap_resource` 的 `-EBUSY` 已有 `devm_ioremap` 回退（`hw.c:1383-1388`）；DT 里 `rkisp` 的 `iommus` 引用会让 rkisp 等 rkisp_mmu 先 probe，rkisp_mmu 占住 `0xfdff1a00`，rkisp 随后走 `-EBUSY` 回退。保持 `reg = 0x10000` 不拆分（拆分反而破坏批量读写依赖的单一连续映射）。
2. **移植 `rockchip_iommu_*` 扩展**：从 `armbian/linux-rockchip rk-6.12-rkr1.1` 回移 enable/disable/mask_irq/unmask_irq/is_enabled/force_reset/get_iommu_base 到 6.18 `rockchip-iommu.c`，去掉 `0002` 的 `#if 0` fallback。
3. **启用**：`&rkisp { iommus = <&rkisp_mmu>; }`、`&rkisp_mmu { status = "okay"; }`，使 `is_mmu=true` 且 `is_dma_contig=false`，走 `vb2_cma_sg` + IOMMU 映射路径。
4. **页表放 32 位可达内存**：`iommu_data_ops_v2.gfp_flags = GFP_DMA32`；否则 8GB 板会把 DTE/PTE 分到 4GB 以上，ISP 取页表失败并报 `BUS_ERROR at 0`。

- 备选：不开 IOMMU，改让 gralloc 输出 CMA 连续缓冲 + VB2_DMABUF 直写——能零拷贝但每块在飞 buffer 都占 CMA，反而更紧，且依赖 gralloc 支持，不如开 IOMMU。
- 回退：`rkisp_mmu` 置 disabled + 移除 `iommus` 即回 CMA 连续路径。

### D5：ISP 直写（A）+ RGA 直写（B）组合

目标是让“ISP → framework buffer”以及“RGA → framework buffer”都不经过 CPU 拷贝。ISP 每帧只有一个 DMA 写目标，因此：

- **A**：选一条与采集尺寸一致的流（ZSL 选 5MP YUV；录像选 1080p 预览或编码中的一条），把它的 framework buffer dmabuf 直接排入 ISP CAPTURE 队列，ISP 直接写入；
- **B**：其余流（预览/第二路 1080p/缩放输出）由 RGA 从 A 的 buffer 读取，并把 RGA CAPTURE 队列也改成 dmabuf，直接写入各自 framework buffer；
- **JPEG BLOB**：从 A 的 buffer 读取编码（后续可把 JpegEncoder 输入也改成 dmabuf；首版允许一次 CPU 读）。

```text
ZSL:   ISP(5MP) --A--> framework 5MP YUV buffer
                              | dmabuf
                              v
                            RGA --B--> framework 1080p 预览 buffer

录像:  ISP(1080p) --A--> framework 1080p buffer #1
                              | dmabuf
                              v
                            RGA --B--> framework 1080p buffer #2
```

- 选择规则：direct 流 = 非 BLOB、尺寸等于采集尺寸、且每个请求都出现的流（优先 id 小者）。
- buffer 生命周期：A 的 framework buffer 需等所有下游（RGA/JPEG）读完再归还 framework；ZSL ring 深度需足够。
- 回退：A 使用 `VB2_MEMORY_DMABUF` + REQBUFS；若协议/导入失败则整体回退现有 MMAP + CPU 拷贝路径；B 失败则回退 CPU 中心裁剪拷贝。

**实施结论（2026-12-16，最终）**：
- framework buffer 实际布局：`ystride=cstride=width`，NV12 高度按 16 对齐（1080→1088），UV 在 `stride*alignedHeight`（2088960）。
- **A + B 均已落地，默认开启**（`debug.6xyun.camera.isp_direct=true`）：
  - A：ISP 直写显式编码 YUV 流（录像）或预览流（纯预览会话）的 framework dmabuf；framebuffer 高度/UV 偏移由 `0013` 在 vb2 CAPTURE 多平面 DMABUF 上透传 `data_offset`，rkisp 写入 gralloc 对齐后的 UV 位置。
  - B：RGA 从 A 的 direct dmabuf 读取，CAPTURE 队列用 DMABUF 直写预览/缩放输出的 framework buffer；RGA 输出格式高度使用目标 buffer 对齐高度（1088），COMPOSE 只写可见 1080 行。
  - 录像时 direct 流就地切到显式 YUV 编码流（不 STREAMOFF，避免 rkaiq 丢 STREAM_START），预览由 RGA 从该 buffer 写。
- **关键坑与修复**：
  1. vb2 的 `vb2_fill_vb2_v4l2_buffer()` 对多平面 CAPTURE 不透传用户态 `data_offset`，导致 ISP/RGA 直写始终退回默认紧凑偏移；`0013` 补齐后 A 直写与 RGA 偏移才真正生效。
  2. DMABUF 模式每帧只排 1 个 direct buffer 会让 ISP 流水线吞吐掉到 ~10fps；采集线程预取最多 3 个待处理请求、提前把各自 direct dmabuf 排入 ISP，帧率恢复 30fps。
  3. RGA 处理 NV12 源时 OUTPUT 格式高度必须使用源 buffer 的真实高度（对齐 1088），再通过 CROP 只取可见 1080 行；若格式高度仍填 1080，RGA 会按紧凑 UV 偏移读取，录像预览底部出现绿线。

### D6：CMA 使用默认 16 MiB

相机 IOMMU 化后不再占用 CMA，按用户决定移除 cmdline `cma=512M`，使用内核默认 16 MiB（`CONFIG_CMA_SIZE_MBYTES`）。Hantro JPEG（`vb2_dma_contig`）与 Codec2 解码 fallback / `default_cma_region` 仍会使用 CMA；若回归出现分配失败，再加回 `cma=64M/128M`。`BoardConfig.mk` 注释说明各消费者。

### D7：P7（ZSL 默认预览 30fps）不纳入

- OV5647 无 5MP30 模式，5MP 硬上限 15fps；ZSL 同时要 5MP 环缓冲 + 1080p 预览 → 采集锁 5MP → 15fps。
- 要 1080p30 + 5MP 静态必须运行时切模式；但 V4L2 不支持流中改尺寸，rkaiq server 固定宽高初始化且无 CHANGERES 重配路径，叠加停/启重初始化竞态。
- 结论：目标态物理不可达，改造跨 HAL + 闭源 rkaiq、风险高收益低。若产品要「默认相机预览 30fps」，属产品取舍，另立项。
- 注：本变更实际实现了「按会话切 sensor 模式」：5MP ZSL 保持 15fps，1080p-only/录像切到 1080p30；这不是 P7（P7 指 ZSL 会话内同时 5MP + 30fps 预览，仍不纳入）。

### D8：传感器模式随会话切换（5MP↔1080p）

HAL 只设置 mainpath 不会改变 sensor 模式；因此 `RkispCamera::configure` 在采集尺寸变化时通过 `/dev/v4l-subdev*`（ov5647）下发 `VIDIOC_SUBDEV_S_FMT`：
- 1920×1080 → 1080p30 模式（DPHY 326Mbps）；
- 2592×1944 → 5MP15 模式（DPHY 350Mbps）。

驱动侧配套（0011）：
- `capture_v21` start_streaming 更新 sensor info 后，若 sensor 分辨率变化调用 `_set_pipeline_default_fmt(dev,false)` 刷新 ISP 输入/裁剪/path；
- MP/SP S_FMT 前也刷新一次，避免切回大分辨率时被旧 source crop clamp。

### D9：rkaiq server 跟随实际 sensor 模式并固定帧率

原 server 在 boot 时按固定宽高 prepare，且首次 STREAM_START 不重配；切到 1080p 后 3A/ISP 参数仍是 5MP，导致不出流。改为：
- 等待 STREAM_START 后从 sensor subdev 读取实际分辨率，再 `init_engine()` + `start_engine()`；
- 按模式固定 AE 帧率：1080p=30fps、5MP=15fps（IQ 默认 `FpsValue=15` 会把 1080p 也压到 15）；
- STREAM_STOP 后 stop/deinit，下一轮重新读取。

## Risks / Trade-offs

- [`rkisp` 寄存器区间拆分可能与硬件定义不符] → 先核对寄存器表；不符则改 syscon/simple-mfd。
- [IOMMU 扩展与 6.18 主线 iommu reset/中断语义不一致] → 分步启用，先探针只验证 probe+出流，再补全扩展；保留 disabled 回退。
- [rkaiq 在 IOMMU 下 dma-buf 导入异常] → 逐节点验证 params/stats/mainpath；失败回退 D4。
- [RGA DMABUF 路径在部分格式/驱动上失败] → 保留 MMAP 拷贝回退并打日志区分。
- [下调 `cma=` 导致解码回退或相机 OOM] → 已移除 `cma=512M`，回归重点看 Hantro JPEG/解码 fallback，异常时加回 `cma=64M/128M`。
- [1080p-only 实测未达 30fps] → 回查 `AE_TARGET_FPS_RANGE`、sensor 模式切换与 rkaiq 帧率设置，不通过降低声明蒙混。
- [A（ISP 直写）多流/多请求 buffer 生命周期复杂] → 先实现 B（RGA 直写）验证收益；A 采用 DMABUF CAPTURE + 槽位管理，保留整体 MMAP 回退。
- [rkaiq server 在 STREAM_START 后初始化导致首帧延迟] → HAL 端 waitFrame 有 2s 超时，前几帧未出不影响启动；后续可做握手优化。

## Migration Plan

1. 第一批：D1 → D2 → D3（低风险，可独立验收）。
2. 第二批：D4.1 → D4.2 → D4.3 → D4.4（IOMMU 前提工程，含 v2 页表 `GFP_DMA32`）。
3. 第三批：D5 的 B（RGA 直写）→ A（ISP 直写）→ D6（CMA 默认值）。
4. 回退：D1/D2 复原默认帧率与规格声明；D3 回退 MMAP 拷贝；D4/D5 关闭 `rkisp_mmu`+移除 `iommus` 并回退 DMABUF 路径；D6 可加回 `cma=`。内核改动需重编/重刷 boot。

## Open Questions

- ~~`rkisp` 是否确实使用 `0xfdff1a00` 区间~~：已核对，寄存器窗口含该区间且驱动批量写已跳过；采用“不拆分 reg + 依赖 `-EBUSY` ioremap 回退”（见 D4.1）。
- D4/D5 完成后 `cma=` 可安全下降到多少（需实测内存/解码回退）。
