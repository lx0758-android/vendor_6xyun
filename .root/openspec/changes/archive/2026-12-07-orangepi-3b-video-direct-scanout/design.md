# Design

## Context

当前路径（`orangepi-3b-decode-bringup`）：

```text
H.264 / HEVC 8bit : VDPU346 ──NV12──> dma-buf ──RGA2/CPU──> YV12 GraphicBlock ──> VOP2
HEVC Main10       : VDPU346 ──NV15──> dma-buf ──RGA2(10bit unpack)──> YV12 ──> VOP2
```

4K Main10 实测平均约 30fps，但单帧 RGA wait 23–58ms、copy 31–84ms，观看抖动；
8bit 4K 也多一次完整搬运。

RK3566 VOP2 支持直接扫描：

- `DRM_FORMAT_NV12` → `VOP2_FMT_YUV420SP`
- `DRM_FORMAT_NV15` → `VOP2_FMT_YUV420SP_10`

因此本变更的目标是 **多格式零拷贝直出**，而不是只针对 NV15：

| 输入 | 解码 CAPTURE | Surface | 显示 |
|---|---|---|---|
| H.264 8bit | NV12 | `YCbCr_420_888`/NV12 | VOP2 NV12 |
| HEVC 8bit | NV12 | `YCbCr_420_888`/NV12 | VOP2 NV12 |
| HEVC Main10 | NV15 | 厂商 `0x15F`/NV15 | VOP2 NV15 |

## 可行性证据（2026-12-05～06）

| 结论 | 证据 |
|---|---|
| VOP2 可扫描 NV15 | `rockchip_vop2_reg.c` 的 `formats_rk356x_esmart[]` 含 `DRM_FORMAT_NV15`；映射为 `VOP2_FMT_YUV420SP_10` |
| NV15 可缩放上屏 | KMS 探针 3840×2160 NV15 → 800×480，棋盘格正确 |
| NV12 可直出 | H.264 / HEVC 8bit 已通过 Codec2 外部 CAPTURE 播放 |
| DSI 在 VP1 | DSI encoder `possible_crtcs=0x2`；Esmart0 `possible_crtcs=0x2` |
| 解码器可导入非连续 GEM | vdec 在 IOMMU 后；`vb2_dc_get_contiguous_size()` 检查连续 IOVA |
| `capture_sg` 不需要 | 已撤回；非连续 GEM 可直接作为 CAPTURE |
| HWC 当前全 CLIENT | `dumpsys SurfaceFlinger --composition`：`usesClientComposition=true`，视频层未走 VOP2 |

## Target Architecture

```mermaid
flowchart LR
    H264["H.264 8bit"] -->|NV12| S1["Surface GraphicBlock<br/>YCbCr_420_888 / NV12"]
    H8["HEVC 8bit"] -->|NV12| S1
    H10["HEVC Main10"] -->|NV15| S2["Surface GraphicBlock<br/>0x15F / NV15"]
    S1 -->|"DRM_FORMAT_NV12"| VOP["VOP2 Esmart<br/>缩放/扫描"]
    S2 -->|"DRM_FORMAT_NV15"| VOP
    VOP --> PANEL["800×480 / HDMI"]
    S1 -.->|"HWC 不能 overlay"| RGA["RGA2 / CPU 回退"]
    S2 -.->|"HWC 不能 overlay"| RGA
```

零拷贝前提：

1. minigbm 能分配 NV12/NV15 GEM，stride/offset 与解码器一致；
2. C2 的 `fetchGraphicBlock` 与解码器 CAPTURE 使用同一 dma-buf；
3. DPB 生命周期正确，Surface 不会提前复用参考帧；
4. HWC 把视频层交给 VOP2，而不是 GPU/客户端合成。

## 内核 delta

需要两个下游 ioctl：

- `patches/kernel/rockchip-drm/0002-drm-rockchip-gem-create-ioctl.patch`
  - `DRM_IOCTL_ROCKCHIP_GEM_CREATE`
  - `DRM_IOCTL_ROCKCHIP_GEM_MAP_OFFSET`

原因：minigbm 真实 rockchip 后端按任意 size 创建 GEM；NV15 需要
`5/4 × width` 的 bytesperline 和 colmv 尾部，`dumb_create` 的 64 字节 pitch
对齐无法表达。6.18 主线没有该 ioctl，缺失时 `gbm_bo_create` 返回 `EINVAL`。

VOP2 的 NV12/NV15 扫描支持已在主线，不需要修改。

## 分阶段与当前状态

### Phase 0：可行性（已完成）

- KMS 探针验证 VOP2 NV15 扫描/缩放；
- 验证 vdec IOMMU 下非连续 GEM 可作 CAPTURE；
- 撤回不需要的 `capture_sg`；
- 资产：`source/hardware/display/test/nv15_scanout_test.{c,README.md}`。

### Phase 1：minigbm 格式与独立直出（已完成）

- 启用真实 rockchip 后端（`-DDRV_ROCKCHIP`）；
- 注册 NV15（`0x15F`）与 NV12 路径；
- 修正 NV15 stride/UV 偏移：严格跟随驱动 CAPTURE 布局
  （4K 实测 `bytesperline=4800, height=2160`），不做额外的 64 行高度对齐；
- 为 NV15 预留 colmv 尾部空间；
- 跨进程导入 GEM 使用标准 `DRM_IOCTL_MODE_MAP_DUMB` 映射；
- 独立闭环：`nv15_decode_scanout_test` 解码 4K Main10 单帧并由 VOP2 扫描。

设备验证：

```text
capture[0]: 3840x2160 stride=4800 uv_off=10368000 size=19701760
frame: 3840x2160 fourcc=NV15 layout=4800/2160
```

### Phase 2：Codec2 外部 CAPTURE（H.264/HEVC8/Main10 已接线）

组件拆分：

| 组件 | 编码 | 输出格式 |
|---|---|---|
| `c2.rkvdec.avc.decoder` | H.264 | `YCbCr_420_888` → NV12 |
| `c2.rkvdec.hevc.decoder` | HEVC 8bit | `YCbCr_420_888` → NV12 |
| `c2.rkvdec.hevc.decoder.main10` | HEVC Main10 | `0x15F` → NV15 |

实现要点：

- 调试属性 `debug.rkvdec.c2.direct`（默认开）；
- shim 新增外部 allocator：返回 dma-buf fd + token；解码器不再引用时回调 C2；
- C2 维护 `token -> GraphicBlock`，保证 DPB 持有期间块不被框架复用；
- C2 直接 `finish()` NV12/NV15 块，不再进入 RGA/CPU copy worker；
- 传给 vb2 的 dma-buf length 使用 `lseek` 读到的真实大小，不能用分配提示值
  （提示值带 256KB 余量，会让 `vb2_dc_attach_dmabuf()` 返回 `-EFAULT`）。

当前结果：

- H.264 4K：能播放、无崩溃，NV12 直出；
- HEVC 8bit：待逐项回归；
- HEVC Main10：C2/Surface 链路已通，但 HWC 仍全 CLIENT，画面仍有异常。

### Phase 3：CCodec / Surface / HWC 接线（进行中）

- CCodec 已接受 NV12/NV15 输出格式并配置 Surface；
- HWC 层面仍全 CLIENT：
  - VP0/HDMI 使用 Smart0（RGB primary）；
  - VP1/DSI 使用 Esmart0（唯一线性 YUV primary）；
  - Smart1/Esmart1 是 RK3566 mirror，内核跳过；
  - Cluster0/1 是 AFBC-only overlay，接不了线性 NV12/NV15；
- 因此有 UI 叠加时，VP1 没有第二个线性平面给视频层，HWC 只能 client 合成；
- Main10 全屏画面仍有“局部重叠/残留”，需要继续区分是 HWC client 合成还是
  VOP2/plane 更新策略问题。

### Phase 4：验收（未开始）

- 4K Main10 全屏 30fps 平滑；
- 4K H.264 / HEVC 8bit、1080p 各格式回归；
- 带音频长播；
- 能力声明与实际路径一致。

## 风险与待决问题

| 风险 | 说明 | 缓解 |
|---|---|---|
| HWC 全 CLIENT | 视频层没有走 VOP2；GPU/软件合成不能采样 NV15 | 先修 HWC 平面选择/合成策略；必要时回退 RGA |
| 单线性平面 | VP1 只有 Esmart0，无法同时承载 UI 和视频 | 全屏直出；有 UI 时回退 |
| Main10 画面异常 | 全屏仍有局部重叠/残留 | 对比全屏/非全屏、HWC composition、plane 更新 |
| 回退路径 | 真实 rockchip 后端下 YV12 的 map/usage 仍有问题 | 重新实现回退或使用 NV12 作为回退 |
| 组件选择 | HEVC 8bit/Main10 依赖 profile 选择正确组件 | MediaCodecList/XML/能力列表回归 |
| 缩放倍率 | 4K→800 是 4.8 倍，Esmart 规格最大 4 倍 | 实测画质；必要时调整分辨率/平面 |

## 决策记录

- **多格式直出，不只 NV15**：NV12 同样走外部分配，避免 8bit 再搬一次；
- **HEVC 拆组件**：8bit NV12 与 Main10 NV15 不能共用一个输出像素格式；
- **NV15 不复用 P010**：打包方式、stride、VOP2 映射都不同；
- **严格跟随驱动布局**：NV15 高度不做 64 行对齐（2160 不是 2176）；
- **不用 `capture_sg`**：IOMMU 下 vb2 已能导入非连续 GEM；
- **mapping 用标准 MAP_DUMB**：自定义 GEM_MAP_OFFSET 对跨进程导入的 GEM 不稳定；
- **直出优先、回退保留**：HWC 不能 overlay 时仍必须能播放。

## 验收基线（2026-12-06 实测）

打开 `debug.rkvdec.c2.profile=1`，直出路径每 60 帧输出一行：

```text
profile direct <w>x<h> fmt=0x.. frames=60 fps=.. submit=..ms pump=..ms next=..ms wait=..ms latency=..ms/..ms
```

2026-12-06 实测（800×480 DSI，全屏，`debug.rkvdec.c2.direct=1`，取稳定期 4 个窗口）：

| 组合 | fps | latency 平均 | latency 最大 | 备注 |
|---|---|---|---|---|
| 4K HEVC Main10 | 30.0 | 87.7ms | 225ms | 前 5 秒启动瞬态未解决 |
| 4K HEVC 8bit | 30.1 | 88.8ms | 142ms | 画面正确 |
| 4K H.264 | 30.0 | 110.8ms | 183ms | 画面正确 |
| 1080p HEVC Main10 | 30.0 | 88.9ms | 143ms | 画面正确 |
| 1080p HEVC 8bit | 30.1 | 96.0ms | 211ms | 画面正确 |
| 1080p H.264 | 30.0 | 129.0ms | 211ms | 画面正确 |

说明：

- `next`/`wait` 实测均 ≈ 0ms：shim 在 `rkvdec_queue()` 内推进解码，取帧时帧已就绪；
  吞吐看 `fps`，单帧成本看 `submit`/`pump`。
- **30fps 源下 `submit` ≈ 30ms 不是 CPU 开销，是显示节流**：`alloc_cb`
  →`fetchGraphicBlock` 在等 Surface 释放缓冲，而 30fps 内容每帧占 2 个 vsync，
  等待时间≈帧周期。同一组合在 60fps 源下 `submit=11.7ms`。因此评估单帧成本
  必须用高帧率源，不能用 30fps 源的 `submit`。
- 端到端时延 88–129ms 约等于 3–4 帧的流水线深度（CCodec 输入队列 + DPB 重排 +
  BufferQueue），与分辨率无关（1080p H.264 反而最高），说明当前瓶颈是**队列深度**
  而不是解码吞吐。
- 若要压低时延，方向是减少 CCodec 输入预取/输出缓冲数量，而不是优化解码器。

## 帧率上限（2026-12-06 实测）

用 `testsrc2` 生成的高帧率源（真实运动）压测，直出路径不受源帧率限制时：

| 组合 | 源帧率 | 实测 fps | submit | pump | latency 平均/最大 | 推算上限 `1/(submit+pump)` |
|---|---|---|---|---|---|---|
| 4K HEVC Main10 | 60 | **55.5**（优化前 51.5） | 11.8ms | 5.2ms | 48.1/91ms | 59fps |
| 4K H.264 8bit | 60 | 60.0（跟随源） | 13.5ms | 0.1ms | 33.9/48ms | 73fps |
| 1080p HEVC Main10 | 120 | 120（跟随源） | 7.0ms | 0.6ms | 21.6/46ms | 131fps |
| 1080p H.264 8bit | 120 | 120（跟随源） | 7.3ms | 0.03ms | 17.0/21ms | 137fps |

结论：

- **只有 4K Main10 触到天花板（51.5fps）**，瓶颈在 CPU 侧：`submit 11.7ms + pump 6.7ms
  ≈ 18.4ms/帧`，与实测周期 19.4ms 吻合；其余组合至少还有 20%~2× 余量。
- 4K H.264、1080p 各组合的 fps 完全跟随源帧率（60 / 120），说明上限在源之上，
  面板 60Hz 也不需要更高。
- `pump` 的差异值得注意：HEVC 10bit 每帧 `pump` 6.7ms（内含取帧时的解码完成等待），
  H.264 只有 0.03–0.1ms（帧在 `submit` 阶段就已就绪）。因此 4K Main10 的优化点
  是减少 `pump` 里的等待，而不是提高主频。

## 优化：去掉空等睡眠（2026-12-07）

`pump` 阶段在 4K Main10 上稳定占 6.7ms，1080p 只有 0.6ms、H.264 只有 0.07ms。
查 `system/cros-codecs` 的 V4L2 后端发现：CAPTURE 队列是 `non_blocking_dqbuf`，
`DeviceHandle::sync()` 在 EAGAIN 后用 `sleep 1ms → 2ms → 4ms …` 指数退避重试。
6.7ms ≈ 1+2+4，正好是三级退避的总和——不是硬件慢，是**睡眠粒度**。

改为在 V4L2 fd 上 `poll(POLLIN)` 等硬件完成（保留 120ms 超时语义），
`dequeue_output_buffer()` 的空闲等待同样改为 `poll(2ms)`。补丁：
`patches/aosp/system/cros-codecs/0011-v4l2-poll-based-dqbuf-wait.patch`。

实测（2026-12-07）：

| 指标 | 修改前 | 修改后 |
|---|---|---|
| 4K Main10 `pump` | 6.7ms | **5.2ms** |
| 4K Main10 上限（60fps 源） | 51.5fps | **55.5fps** |
| 4K Main10 端到端时延 | 52.4ms | **48.1ms** |

分析：退避睡眠只占 1.5ms 左右，剩下的 5.2ms 是**真实的硬件解码等待**。
当前 4K Main10 单帧成本 `submit 11.8 + pump 5.2 ≈ 17.0ms`，60fps 周期是
16.6ms，差 0.4ms（约 8%）。

要把这 8% 补上，唯一办法是让「等待本帧解码完成」和「提交下一帧」重叠
（pump 放到 submit 之前）。代价是交付又晚一帧，时延从 48ms 涨到 65ms 左右
—— 对 30fps 片源属于负优化，因此**不做**：30fps 源只需要 33ms/帧，当前有
接近 2 倍余量。

剩余时延（48ms @60fps / 88ms @30fps）由 CCodec 输入预取与 Surface 缓冲
深度决定，属于 AOSP CCodec 侧，不在本变更内调整。

### 时延模型验证

| 组合 | latency | 帧周期 | 流水线深度 |
|---|---|---|---|
| 4K Main10 @60fps | 52.4ms | 19.4ms | 2.7 帧 |
| 4K H.264 @60fps | 33.9ms | 16.6ms | 2.0 帧 |
| 1080p @120fps | 21.0ms | 8.3ms | 2.5 帧 |
| 4K Main10 @30fps | 87.7ms | 33.3ms | 2.6 帧 |

**时延 ≈ 流水线深度 × 帧周期**，深度稳定在 2–3 帧。这解释了为什么 30fps 源下时延
是 88ms、60fps 源下降到 52ms、120fps 源下降到 21ms —— 与解码能力无关。
所以「把各环节时延相加」不等于最大帧率，它等于深度 × 周期；最大帧率是
`1 / max(单帧 CPU 成本, 单帧硬件解码时间)`。
