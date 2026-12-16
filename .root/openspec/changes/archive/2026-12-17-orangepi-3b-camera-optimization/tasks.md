# Tasks

## 1. 默认帧率与 1080p30 声明（P1/P2）

- [x] 1.1 为 `constructDefaultRequestSettingsImpl` 增加采集尺寸入参，由 `CameraDeviceSession::configureStreams` 在 `mCamera.configure()` 成功后传入；验证：代码审阅确认每次会话都能拿到实际采集尺寸。
- [x] 1.2 调整默认请求 `AE_TARGET_FPS_RANGE`：`VIDEO_RECORD` 或 1080p-only 采集给 30-30，5MP ZSL 给 15-15；验证：录像与 1080p-only 会话日志中 fps range 为 30-30。
- [x] 1.3 真机验证 1080p-only 会话帧率 ≥29fps；验证：实测帧率记录与日志。
- [x] 1.4 更新 `device/camera-stack` 规格与验收记录，声明 1080p30 并注明 ZSL 15fps 为硬件上限；验证：`openspec validate orangepi-3b-camera-optimization` 通过且规格文案与实测一致。

## 2. RGA DMABUF 直读 ISP 缓冲（P3）

- [x] 2.1 在 `RkispCapture` 中通过 `VIDIOC_EXPBUF` 导出 ISP capture 缓冲 dmabuf；验证：导出的 fd 可被 V4L2 DMABUF 入队使用。
- [x] 2.2 将 `RgaConverter` 的 OUTPUT 队列改为 `V4L2_MEMORY_DMABUF` 入队读取 ISP 缓冲，失败时回退现有 MMAP+拷贝路径；验证：日志可区分走的是 DMABUF 还是回退路径。
- [x] 2.3 真机验证 5MP→1080p 预览画面一致且 CPU 占用较改动前下降；验证：已有优化后 `top` 采样（拍照预览 HAL 7.6%、cameraserver 6.3%、rkaiq 4.0%；录像预览 HAL 9.6%、cameraserver 9.0%、rkaiq 6.0%；录像 HAL 7.6%、cameraserver 8.0%、rkaiq 5.3%），优化前基线未单独采集。

## 3. rkisp IOMMU（P4）

- [x] 3.1 核对 ISP 是否使用 `0xfdff1a00` 寄存器区间，确定 `rkisp` reg 拆分或 syscon/simple-mfd 方案；验证：结论写入 design Open Questions 并选定实现。
- [x] 3.2 按 3.1 结论修改 `0006-arm64-dts-rockchip-camera.patch` 消除 `rkisp` 与 `rkisp_mmu` 地址重叠；验证：内核 probe 无 `-EBUSY`/资源冲突日志。
- [x] 3.3 从 vendor 6.12 回移 `rockchip_iommu_*` 扩展到 6.18，移除 `0002` 中 `#if 0` fallback 并确保编译通过；验证：modpost 无未定义符号。
- [x] 3.4 启用 `&rkisp { iommus = <&rkisp_mmu>; }` 与 `&rkisp_mmu { status = "okay"; }`；验证：启动日志显示 `is_mmu=true` 且 `is_dma_contig=false`。
- [x] 3.5 真机验证 1080p30/5MP 出流、帧内容非零、反复启停无 page fault；验证：`dmesg` 无 fault addr、帧率与帧内容检查通过。
- [x] 3.6（用户决定跳过）验证回退路径：关闭 `rkisp_mmu` 并移除 `iommus` 后仍能走 CMA 连续缓冲出流；验证：用户确认跳过，不执行。
- [x] 3.7 更新 `kernel/camera-stack` 规格与 `patches/kernel/camera-isp-v21/README.md`（已知限制从「CMA 直连」改为「IOMMU 启用」及回退方法）；验证：文档与现状一致，validate 通过。
- [x] 3.8 HAL 在采集尺寸变化时通过 `/dev/v4l-subdev*` 切换 ov5647 sensor 模式（5MP15/1080p30），并补 ueventd/SELinux 权限；验证：日志 `setSensorMode` 双向成功。
- [x] 3.9 rkisp 在 start_streaming 与 MP/SP S_FMT 前按 sensor 当前格式刷新 pipeline（0011），避免不出流或 S_FMT 被 clamp；验证：5MP↔1080p 双向切换正常出流。
- [x] 3.10 rkaiq server 在 STREAM_START 后读取实际 sensor 分辨率重新 prepare，并按模式固定 30/15fps；验证：录像 1080p 实测约 30fps。

## 4. 零拷贝 A+B（P5）

### 4.1 B：RGA 直写 framework buffer

- [x] 4.1.1 在 `CachedStreamBuffer` 暴露 framework buffer 的 dmabuf fd（从 native handle 获取）。
- [x] 4.1.2 `RgaConverter` 的 CAPTURE 队列改为 `V4L2_MEMORY_DMABUF`，新增 `scaleTo(src, dstFd, length)`；失败回退 CPU 中心裁剪拷贝。
- [x] 4.1.3 `RkispCamera::fill()` 对缩放/同尺寸输出优先走 RGA 直写 framework buffer，并加布局检测，不匹配回退 CPU；日志区分 `rga: layout -> direct/cpu-fallback`。
- [x] 4.1.4 真机验证预览/录像画面正确（B：无绿线），CPU 较改动前下降；验证：日志与 `top` 对比记录。

### 4.2 A：ISP 直写 framework buffer

- [x] 4.2.1 `RkispCapture` 增加 DMABUF CAPTURE 模式：REQBUFS `V4L2_MEMORY_DMABUF`、槽位管理、按请求 QBUF framework fd；整体失败可回退 MMAP 模式。
- [x] 4.2.2 会话配置时选择 direct 流（非 BLOB、尺寸等于采集尺寸、每个请求都出现的流，优先 id 小者），并在 `processCaptureRequest` 阶段导入/排队其 dmabuf（等待 acquire fence）。
- [x] 4.2.3 `captureOne/fill` 将 direct 流标记为已由 ISP 写入；其余流用 B（RGA 读 direct buffer 并直写）或 CPU 回退；JPEG BLOB 从 direct buffer 编码。
- [x] 4.2.4 真机验证 ZSL/录像零拷贝正确：ISP 直写编码 YUV 流（A）+ RGA 从 direct dmabuf 写预览（B）；录像帧率约 30fps，拍照/录像预览与录像文件均无绿线。
- [x] 4.2.5 vb2 多平面 CAPTURE 透传 `data_offset`（0013），修复 gralloc 对齐高度 UV 偏移（1080→1088）无法到达 ISP/RGA 驱动的问题。
- [x] 4.2.6 采集线程预取最多 3 个请求并提前排队 direct dmabuf，解决 DMABUF 单 buffer 导致的 ISP ~10fps 吞吐问题。
- [x] 4.2.7 RGA 源/目标格式高度按 buffer 真实高度（1088）配置、CROP/COMPOSE 只取可见 1080 行，修复录像预览底部绿线。

## 5. CMA 收敛与文档修正（P6）

- [x] 5.1 更正 `BoardConfig.mk` CMA 注释（默认 16 MiB、相机经 IOMMU 不占 CMA、Hantro/解码 fallback 仍用 CMA）；验证：注释与代码现状一致。
- [x] 5.2（按用户决定移除 `cma=512M`，默认 16MiB；回归观察 JPEG/解码 fallback，必要时加回 `cma=64M/128M`）已移除 cmdline `cma=512M` 并回归预览/5MP 拍照/录像，未出现 CMA 分配失败；验证：`BoardConfig.mk` 与验收记录同步。

## 6. 集成验收

- [x] 6.1 回归预览/5MP 拍照/录像/3A/open-close 20 次在改动后均不回归；验证：用户已完成预览/5MP 拍照/录像/切换/CPU 采样复测，已知偶发编码器 QBUF 问题记入验收备注。
- [x] 6.2 执行 `openspec validate orangepi-3b-camera-optimization --strict` 并确认两份 spec 的全部场景有对应结果；验证：校验通过，验收记录覆盖 P1–P6，P7 仅保留关闭结论，change 已归档。

## Workflow follow-up

- 归档变更并确认归档后两份主规格保留更新后的 Requirement 与 Scenario。
