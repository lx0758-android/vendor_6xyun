# Tasks

## 1. Phase 0：可行性验证（已完成）

- [x] 1.1 验证 VOP2 Esmart 平面支持 `DRM_FORMAT_NV15` 并缩放到当前显示模式；验证：KMS 探针在 VP1（CRTC index 1）上把 3840×2160 NV15 扫到 800×480，棋盘格正确
- [x] 1.2 验证 DSI 与 NV15 平面的 CRTC 绑定；验证：DSI encoder `possible_crtcs=0x2`，NV15 平面 `possible_crtcs=0x2`，不再回退到 VP0
- [x] 1.3 验证解码器可将非连续 GEM dma-buf 作为 CAPTURE；验证：64MB DRM GEM 在 `capture_sg=0` 下解码 1080p Main10 画面正确（IOMMU 连续 IOVA）
- [x] 1.4 撤回不需要的 `capture_sg` 内核补丁，清理 C2 的 `heap=system/gem` 实验代码；验证：内核树回到 0008 补丁状态，组件无 GEM/system 分配分支
- [x] 1.5 将探针与结论写入设计文档；验证：`nv15_scanout_test` README 记录 `UNIVERSAL_PLANES`、VP1、强制 CRTC 用法
- [x] 1.6 确认内核 delta：VOP2 NV15 支持在主线，vdec IOMMU 由当前解码变更提供，`capture_sg` 已撤回；验证：`grep DRM_FORMAT_NV15 rockchip_vop2_reg.c`、`iommus = <&vdec_mmu>` 存在，rkvdec 无 `capture_sg`/`VIDEOBUF2_DMA_SG` 残留

## 2. Phase 1：minigbm 格式与独立直出（已完成）

- [x] 2.1 启用 minigbm 真实 rockchip 后端，并注册 NV15/NV12 所需的格式与 usage
- [x] 2.2 cros_gralloc/gralloc4 完成 HAL 格式 ↔ `DRM_FORMAT_NV15` / NV12 映射与 buffer 描述
- [x] 2.3 修正 NV15 的 stride/height/UV 偏移与 rkvdec `bytesperline` 一致；验证：KMS 探针 `stride=4800, uv_off=10368000`
- [x] 2.4 让 shim 解码到 minigbm NV15 dma-buf，并修正 vb2 length 使用真实 dma-buf 大小
- [x] 2.5 完成“解码 → minigbm NV15 → VOP2 扫描”的独立闭环；验证：4K Main10 单帧在 KMS 上正确显示，RGA 不参与
- [x] 2.6 补齐内核 `ROCKCHIP_GEM_CREATE` / `ROCKCHIP_GEM_MAP_OFFSET` ioctl
- [x] 2.7 跨进程导入 GEM 改用标准 `DRM_IOCTL_MODE_MAP_DUMB`；验证：C2 映射不再失败，system_server 截图不再崩溃

## 3. Phase 2：Codec2 外部 CAPTURE 缓冲（多格式接线已完成）

- [x] 3.1 C2 按编码/位深声明输出格式：H.264/HEVC8 → NV12，Main10 → NV15；验证：CCodec 输出格式与块格式匹配
- [x] 3.2 用 Surface GraphicBlock 的 dma-buf fd 作为解码器 CAPTURE（外部缓冲池），取消 RGA/CPU 中转
- [x] 3.3 HEVC 拆分为 8bit/Main10 两个组件，避免一个组件声明两种输出格式
- [x] 3.4 直出模式禁用 copy worker；`token=0` 不再掉回会崩溃的旧路径
- [ ] 3.5 实现 DPB 引用计数与块回收，预取数量与框架块池上限对齐；验证：长播无块泄漏/饥饿
- [ ] 3.6 修复/重建回退路径：直出不可用或 HWC 不支持时切回可工作的 RGA/CPU 路径；验证：注入失败后仍能播放

## 4. Phase 3：CCodec / Surface / HWC 接线（进行中）

- [x] 4.1 CCodec 接受组件声明的 NV12/NV15 输出格式并配置 Surface；验证：H.264 NV12 直出已播放
- [ ] 4.2 drm_hwcomposer 把视频层交给 VOP2 primary/overlay；验证：`dumpsys SurfaceFlinger --composition` 出现 `DEVICE`
- [ ] 4.3 验证全屏 HEVC Main10 的画面正确性，消除局部重叠/残留
- [ ] 4.4 验证 UI/动画叠加时不得 GPU 合成 NV15；若无法 overlay，自动回退 RGA
- [ ] 4.5 验证 800×480 与 HDMI 输出的缩放/letterbox 行为；验证：画面比例正确、无偏移

## 5. Phase 4：验收

- [ ] 5.1 4K HEVC Main10 全屏 30fps 平滑：fps=30.0、latency=87.7/225ms 已达标，但播放起始约 5 秒仍有花屏瞬态，未通过
- [x] 5.2 4K H.264 / 4K HEVC 8bit 回归：30fps，记录 fps / next / wait / latency，画面正确
- [x] 5.3 1080p H.264 / HEVC / Main10 回归：30fps，记录 fps / next / wait / latency
- [ ] 5.4 4K Main10 + 音频连续播放 ≥10 分钟，无冻结、无内存增长
- [ ] 5.5 能力声明同步：按编码/位深/分辨率分别声明直出与回退边界
- [x] 5.6 直出性能指标可用：`debug.rkvdec.c2.profile=1` 时每 60 帧输出 `profile direct ... fps/submit/pump/latency`；验证：4K Main10 播放时 logcat 可见该行且不含 RGA 字段
- [x] 5.7 记录验收基线：把各组合的 fps 与平均/最大时延写入 design.md 的“验收基线”一节
- [x] 5.8 高帧率上限实测：用 `testsrc2` 生成 4K@60 / 1080p@120 源压测；验证：4K Main10 上限 51.5fps（CPU `submit+pump` 受限），4K H.264 ≥60fps，1080p 各组合 ≥120fps，结果写入 design.md「帧率上限」
- [x] 5.9 去掉 V4L2 等待里的指数退避睡眠：`DeviceHandle::sync()` / `dequeue_output_buffer()` 改为 `poll(POLLIN)`；验证：4K Main10 `pump` 6.7 → 5.2ms、fps 51.5 → 55.5、时延 52.4 → 48.1ms（剩余 5.2ms 为真实解码等待，不再优化）
