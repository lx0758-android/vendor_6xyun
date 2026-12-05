# Design

## Context

见 `proposal.md` 的 Why。当前可核实的状态：

- RK3566 有两条解码路径：
  - `VDPU2 @0xfdea0000`（Hantro，1080p H.264/VP8/MPEG2），主线 hantro 已支持但是 stateless：
    `kernel-6.18/common/drivers/media/platform/verisilicon/rockchip_vpu_hw.c:774`
  - `VDPU346/rkvdec2 @0xfdf80200`（4K H.264/HEVC），6.18 无驱动；
    6.18 的 `drivers/media/platform/rockchip/rkvdec/` 只有 rk3399 一代，连 HEVC 文件都没有。
- 主线 VDPU381/VDPU383（RK3588/RK3576）的重构与 HEVC 支持在 v6.19 **之后**（2026-01-09）
  才合入 master；VDPU346（RK3566/RK3568）系列到 2026-12 仍未进入 master，当前最新为
  **v6（2026-11）**，已包含读缓存配置与 400 MHz 时钟修复。
- v6 明确 VDPU346 为单核、最高 4096x2304、H.264 L5.1、HEVC Main/Main10 L5.1，无 VP9/AV1/AVS2。
- v6 仍复用 `vdpu381_rcb_sizes`；按 RK3568 TRM V1.1 Part2 §10.4.8 Table 10-9，
  VDPU346 的临时缓冲比 VDPU381 小（例如 filtc col 36×height 对 67×height），
  但寄存器槽位仍是同样的 10 个。
- `external/v4l2_codec2` 是纯 stateful 实现（全仓无 `V4L2_CID_STATELESS_*`/Request API），
  但其 `V4L2ComponentStore` 已定义 H.264/HEVC/VP8/VP9 解码组件名；
  当前厂商服务只注册了两个 encoder（`vendor/6xyun/source/hardware/media/codec2/service.cpp`）。
- AOSP `system/cros-codecs`（Rust，BSD-3）提供 stateless 解码：
  `src/decoder/stateless/{h264,vp8,vp9,av1}/v4l2.rs` 与
  `src/backend/v4l2/decoder/stateless.rs`；**HEVC 只有 `h265/vaapi.rs`，没有 V4L2 后端**。
  它带 `ccdec` CLI 与 `c2_wrapper` 骨架，但不在 `android17-release` manifest 中，
  已通过 local manifest 以 `main` 分支引入（见 D10）；
  AOSP main 声明 `drm 0.12`/`nix 0.28`/`v4l2r 0.0.5`，本树为 `drm 0.15`/`nix 0.29`/`v4l2r 0.0.7`；
  逐符号核对后确认源码无需改动，Soong 侧只需修 `libgbm_sys` 的可见性路径（见 D10）。
- 6.18 的 V4L2 uAPI 已具备 stateless HEVC/H.264、Request API 与 `rockchip,rk3568-iommu`；
  缺的只有驱动和用户态。
- 板级内核为 6.18 mixed build：板级只能加模块；`gki/aarch64/symbols/6xyun` 是非 GKI 符号白名单。
- 已核实 GKI 内建：`MEDIA_SUPPORT/VIDEO_DEV/MEDIA_CONTROLLER/V4L2_MEM2MEM_DEV/VIDEOBUF2_*`、
  `SRAM/GENERIC_ALLOCATOR/ROCKCHIP_IOMMU`（`kernel-6.18/out/orangepi3b/dist/kernel_aarch64_dot_config`）；
  `V4L2_H264`/`V4L2_VP9` 不在内建列表中，会以模块出现。

约束：

- 不引入 MPP/`mpp_service` 私有栈；MPP 仅作为失败后的备选，另立变更；
- 不升级板级内核版本，回移以补丁序列随板级维护；
- 不修改 `media.c2.hal.selection`；
- 所有能力必须有回退路径。

## Goals / Non-Goals

**Goals:**

- 通过主线 stateless V4L2 交付 RK3566 的 H.264 硬件解码，再补 HEVC V4L2 后端交付 HEVC；
- 先达成 1080p 稳定播放，再攻 4K；
- 应用可通过 MediaCodec 枚举并使用硬件解码，硬件不可用时回退软件；
- 解码能力声明与内核实测能力一致；
- 解码栈可独立禁用/卸载，不影响现有编码、显示与软件编解码器。

**Non-Goals:**

- 不实现 VP9/AV1/AVS2（VDPU346 的 VP9 支持仍在主线 WIP）；
- 不实现 secure decode、HDR；10bit 已在 11.4 补齐（1080p Main10 平滑，4K Main10 按 RGA 边界声明）；NV15 零拷贝直出另立变更；
- 不实现 MPP 栈；
- 不承诺与 RK3588 相同的 4K60 性能；
- 不把回移代码上游化，补丁只随板级维护。

## Decisions

### D1：选择主线 stateless，不选择 MPP

| 维度 | 主线 stateless | MPP |
| --- | --- | --- |
| 接口 | 标准 V4L2 + Request API | 私有 ioctl |
| 内核 | 6.19 重构 + VDPU346 v3（未合入） | 厂商 `mpp_service`（6.1/6.12） |
| 用户态 | 需引入 stateless 解码库并自研 C2 组件 | libmpp + 参考 C2 实现 |
| 格式 | H.264/HEVC | H.264/HEVC/VP9（视 MPP 实测） |
| 安全面 | 主线驱动，解析在用户态 | 私有 ioctl，公开审计有堆破坏历史 |
| 维护 | 跟随主线，驱动合入后可删补丁 | 长期维护厂商栈 |

选主线的原因：接口标准、长期可维护、不引入私有 ABI。代价是 VDPU346 驱动未完成、stateless C2 无 AOSP 先例，因此本设计把“驱动 RCB 修正”和“用户态 stateless 栈”拆成独立门槛，任何一个不成立都可以停下。

### D2：驱动基线取 mainline master，不回移单个补丁

6.18 的 rkvdec 只有 rk3399 一代，VDPU346 依赖整套重构：

- `rkvdec-cabac.c`、`rkvdec-h264-common.c`、`rkvdec-hevc{,-common}.c`、`rkvdec-rcb.c`
- `rkvdec-vdpu381-{h264,hevc}.c`、`rkvdec-vdpu383-{h264,hevc}.c`
- `rkvdec.c` 的 ctrl/fmt descriptor 架构与 `structs instead of writel`

只回移 VDPU346 的 103 行增量没有意义，必须整体替换目录。

**修正**：这套重构并未进入 v6.19 tag，而是 v6.19 之后（2026-01-09）才进入 mainline。
因此基线取 mainline master 的 `19cc08c1a6a650f8e54c0461ff198be6448f425d`（2026-11-30），
相关提交：`3595375c23`、`e5aa698ea6`、`c9a59dc2ac`、`e3b5b77e36`、`e5640dbb99`、`dc6898981f`。
VDPU346 补丁本身也更新到了 v6（2026-11-21，series 1218195），见 `0001` 补丁与 `README.md`。

不选择“升级到 7.x”的原因：板级 GKI/KMI 体系固定在 `android17-6.18`，升级内核是另一个量级的项目。

### D3：RCB 表按 TRM 对齐，与驱动回移同批完成

依据 RK3568 TRM V1.1 Part2 §10.4.8 Table 10-9（p474–475）建立 `vdpu346_rcb_sizes[]`：

- 按 codec 需要取尺寸，H.264/HEVC 共用一张表时取两者较大值；
- TRM 的临时缓冲清单没有 `intrar`、`transdc`、`strmdr`，但寄存器章节（p617–p619）里
  VDPU346 仍有 VDPU381 的 10 个 `rcb_base[]` 槽位，因此这三项保留父代尺寸、硬件不读；
- 相比直接复用 `vdpu381_rcb_sizes[]`（22×width、67×height），新表显著降低 SRAM 占用。

**修正**：v6 补丁序列已包含“每帧配置并清空三个读缓存”（patch 3/5），明确修复 RK3568 上
部分 H.264/HEVC 码流输出错误；并新增 400 MHz 时钟（patch 5/5，本树 GPLL 1200 MHz 下
297 MHz 取整只有 240 MHz）。因此 4K 花屏的主因是读缓存与时钟，不是单纯 RCB 复用。
RCB 表仍按 TRM 落地，作为正确性对齐与 SRAM 优化，不再作为 4K 的唯一 Go/No-Go 条件。

### D4：用户态选择 AOSP cros-codecs，不选择 GStreamer

| 方案 | 语言/许可 | V4L2 stateless 解码 | 代价 |
| --- | --- | --- | --- |
| AOSP `system/cros-codecs` | Rust，BSD-3 | H.264/VP8/VP9/AV1；HEVC 只有 VA-API | 需补 HEVC V4L2 后端；crate 已核对兼容；不在 release manifest |
| GStreamer `v4l2codecs` | C，LGPL-2.1+ | H.264/HEVC/VP8/VP9/AV1 | 需引入 GStreamer core/base/video/codecparsers；插件不是库 |
| `libva-v4l2-request` | C，LGPL/MIT | H.264/HEVC/MPEG2 | 2019 年后无更新，已不适合 6.18 |
| FFmpeg `v4l2request` | C，LGPL | H.264/HEVC/VP8/VP9/AV1 | Request API 支持仍是 PR，master 未合入 |

选 cros-codecs 的理由：

- 它是 AOSP 自己的库，BSD-3，**解码器本身就是 stateless**：
  `src/decoder/stateless/`、`src/backend/v4l2/decoder/stateless.rs`、`src/device/v4l2/stateless/request.rs`；
  README 里的 “stateful” 指的是编码器和一条过时的计划项，以代码为准。
- H.264 的 V4L2 后端可直接用（`src/decoder/stateless/h264/v4l2.rs`），`src/codec/h265/` 的
  parser/DPB/picture 也完整，只缺 `h265/v4l2.rs` 与 `controls/h265.rs`。
- 自带 `ccdec` CLI 和 `c2_wrapper`（`C2DecoderBackend`/`C2Worker`/`C2DecodeJob`）骨架，
  内核验收与 C2 集成都已有起点。
- GStreamer 的 “HEVC 现成” 代价是一整套框架依赖和 pipeline 适配，长期升级也要跟着
  GStreamer 走；在 HAL 进程里不划算。

边界：Codec2 组件仍用 C++（与现有编码器一致），cros-codecs 以 Rust 库形式提供，
中间加一层很小的 C ABI shim（create/queue/dequeue/flush/destroy），避免在 C++ 里直接碰 Rust 类型。

### D5：Codec2 组件架构

```mermaid
flowchart TB
    APP["App / ExoPlayer"] --> MC["MediaCodec"]
    MC --> XML["/vendor/etc/media_codecs_c2.xml<br/>c2.rkvdec.avc.decoder<br/>c2.rkvdec.hevc.decoder"]
    XML --> SVC["android.hardware.media.c2-service-6xyun"]
    SVC --> ENC["v4l2 encoder store<br/>c2.v4l2.*.encoder"]
    SVC --> DEC["rkvdec decoder 组件<br/>C++ SimpleC2Component"]
    DEC --> SHIM["C ABI shim<br/>libcros_codecs_shim"]
    SHIM --> LIB["cros-codecs (Rust)<br/>stateless 解析 + DPB"]
    LIB -->|"/dev/video*"| K["rockchip-vdec.ko<br/>V4L2 stateless M2M"]
    K --> HW["VDPU346 + iommu + SRAM"]
    DT["vdec / vdec_mmu / sram 节点"] -.-> K
```

- `IComponentStore/default` 全局只能有一个实例，解码组件必须并入现有服务；
- 编码与解码在同一进程但独立组件实例，解码初始化失败时只跳过解码注册；
- 组件基类用 `frameworks/av/media/codec2/components/base`，不复用 `v4l2_codec2` 的 stateful `V4L2Decoder`；
- 组件名 `c2.rkvdec.avc.decoder`、`c2.rkvdec.hevc.decoder`。

### D6：缓冲策略：先拷贝，后零拷贝

首版：cros-codecs 的 V4L2 后端用 `V4l2MmapVideoFrame` 管理 CAPTURE buffer，
解码后拷贝到 C2 输出图形块。原因：

- Android C2 的 Surface 缓冲数量有限，DPB 需要额外缓冲；
- 首版优先保证正确性（显示顺序、时间戳、动态分辨率）；
- cros-codecs 当前的 V4L2 帧是 mmap 帧，不是 dma-buf 导出帧，零拷贝需要扩展帧类型，
  或把 C2 的 dma-buf 导入 CAPTURE 队列，属于二期工作。

二期：把 C2 graphic block 的 dma-buf 直接导入 CAPTURE 队列，或扩展 cros-codecs 的
V4L2 帧类型以导出 dma-buf，实现 Surface 零拷贝；失败自动回退拷贝路径并打日志。

10bit：VDPU346 输出 packed `NV15`；RK3566 数据手册 §1.2.10 明确 RGA 支持
`YUV420SP10bit` 输入、`YUV-8bits` 输出，RGA2 硬件带 10bit unpack 与 10→8 舍入。
因此规格定为 **NV15 → RGA2（硬件解包/舍入）→ 8bit YV12**，CPU 只作为 RGA 不可用时的
fallback，不做 10bit 主路径。主线 RGA 驱动需要补 `NV15` 源格式（见
`source/patches/kernel/rga/0003-rga-nv15-10bit.patch`）。

### D7：模块交付与 KMI

- `CONFIG_VIDEO_ROCKCHIP_VDEC=m`，模块名 `rockchip-vdec.ko`；
- Kconfig 会带出 `V4L2_H264=m`、`V4L2_VP9=m`，必须把 `v4l2-h264.ko`、`v4l2-vp9.ko` 加入 `_ORANGEPI3B_MODULE_OUTS` 与 `modules.load`，顺序在 `rockchip-vdec.ko` 之前；
- GKI 已内建的 media/SRAM/IOMMU 项不动；
- 构建期未解析符号按既有流程补 `gki/aarch64/symbols/6xyun`，不修改 GKI 基线。

### D8：设备树

在 `rk356x-base.dtsi` 增加，默认 `disabled`，板级 dts 打开：

- `sram@fdcc0000`（0xb000）下的 `rkvdec_sram`；
- `vdec@fdf80200`：`function`（0xfdf80200）、`link`（0xfdf80100）、`cache`（0xfdf80700）三组 reg；IRQ 91；5 路 clock（`ACLK_RKVDEC`、`HCLK_RKVDEC`、`CLK_RKVDEC_CA`、`CLK_RKVDEC_CORE`、`CLK_RKVDEC_HEVC_CA`）；5 路 reset；`RK3568_PD_RKVDEC`；
- `vdec_mmu@fdf80800`：双 bank，主线 `rockchip,rk3568-iommu`。

注意：不使用厂商 MPP 的 `rockchip,rkv-decoder-rk3568` 与 `rockchip,iommu-v2`。

### D9：能力声明

首版清单只声明：

| 格式 | 尺寸 | Profile/Level | 输出 |
| --- | --- | --- | --- |
| H.264 | 64x64 – 4096x2304 | 到 L5.1 | NV12 8bit |
| HEVC | 64x64 – 4096x2304 | Main/Main10，到 L5.1 | NV12 8bit；Main10 为 NV15，经 RGA2 输出 YV12 |

不声明 VP9/AV1、secure。10bit 只声明已验证的 1080p HEVC Main10；4K Main10 按 RGA2 实测边界声明（平均约 30fps、存在 45–50ms 尖峰，不声明为平滑实时）。清单按阶段打开：H.264 首版即声明；HEVC 在 V4L2 后端完成并通过 `ccdec`/fluster 后加入；4K 在 RCB 修正验证后加入。

帧率能力同样是能力声明的一部分，不能只写尺寸：

- 当前实测 4K 上限约 **20–22fps**（单帧 45–50ms，CPU 拷贝占约 27ms），见 11.5；
- 目标：11.7 消除第二段 4K 拷贝后单帧 < 33ms、`profile` fps ≥ 30（留余量取 35+），届时按实测更新 `media_codecs_c2.xml` 与能力声明；
- 若优化后仍达不到 30fps，必须在清单/文档中写明“4K 约 20fps 上限”并配合降级策略，不得让应用误以为可实时播放 4K30（见 13.5）。

### D10：补丁与目录

- 内核：回移与 RCB 修正以补丁序列留档到
  `vendor/6xyun/source/patches/kernel/rkvdec-vdpu346/`，记录上游 v3 的来源与本地修正；
- 用户态：已通过 local manifest 引入 `system/cros-codecs`，使用 AOSP `main` 分支
  （当前 HEAD `5ff6d693ffae0b36935b8fc13092c733b4c2646f`，2025-03-10，长期未更新；
  若后续出现漂移再改为固定 SHA）；
  选择 `main` 而非 `android16-qpr2-release`，是因为后者的 `Android.bp` 额外依赖
  `libvulkano`/`librand`/`libstatic_assertions`，在 Android 17 上构建风险更高；
  若后续 local manifest 方式不兼容，再退到
  `vendor/6xyun/source/third_party/cros-codecs/`；
  C2 组件与 shim 放 `vendor/6xyun/source/hardware/media/codec2/`；
- cros-codecs 的 HEVC V4L2 改动优先以补丁形式保存在
  `vendor/6xyun/source/patches/aosp/system/cros-codecs/`（若走 local manifest），
  或直接落在 vendor 副本中；保持 `repo sync` 后可幂等重放；
- AOSP 上游仓库不提交本地修改；如确需改 `external/v4l2_codec2`，走
  `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/` 的幂等补丁流程。

### D11：HEVC V4L2 后端的实现边界

cros-codecs 的 HEVC 只有 VA-API 后端，本变更需要补齐 V4L2 后端：

- 新增 `src/device/v4l2/stateless/controls/h265.rs`：封装 `V4L2_CID_STATELESS_HEVC_*`
  （SPS/PPS/DECODE_PARAMS/SCALING_MATRIX/START_CODE/DECODE_MODE/EXT_SPS_ST_RPS/EXT_SPS_LT_RPS）；
- 新增 `src/decoder/stateless/h265/v4l2.rs`：实现 `StatelessH265DecoderBackend`，
  参考 `h265/vaapi.rs` 与 `vp9/v4l2.rs`；
- 在 V4L2 后端注册 HEVC，使 `C2V4L2Decoder` 能实例化 H.265；
- 复用 `src/codec/h265/` 的 parser、DPB 与 picture，不重复实现码流解析；
- 先用 `ccdec` 解 1080p HEVC，再用 fluster 的 HEVC 向量验证，最后接 C2；
- 该改动可回馈 AOSP/ChromiumOS，不改变上游 API。

### D12：ccdec 适配主线驱动——去掉 GBM，按 NV12 选 ImportingDecoder

设备上跑 `ccdec` 先崩在 GBM，根因是 cros-codecs 的 V4L2 路径按 ChromeOS
下游 rkvdec 写死，两处必须改（补丁
`vendor/6xyun/source/patches/aosp/system/cros-codecs/0004-ccdec-v4l2-mmap-frames-no-gbm.patch`）：

| 位置 | 上游行为 | 主线驱动的事实 | 处理 |
| --- | --- | --- | --- |
| `examples/ccdec/main.rs` | 无条件 `GbmDevice::open("/dev/dri/renderD128")` | 节点存在但 minigbm `gbm_create_device()` 返回 NULL；解码路径本就不需要 GBM | GBM 仅 `vaapi` 生效；`v4l2` 帧池改用 `V4l2MmapVideoFrame`，与 `c2_decoder.rs:218` 的辅助池同构 |
| `c2_wrapper/c2_v4l2_decoder.rs` | `supported_output_formats()` 只报 `MM21`（16x32 tile） | `VIDIOC_ENUM_FMT` 实测 CAPTURE 只有线性 `NV12` | 追加 `NV12`，使请求 NV12 时命中 `ImportingDecoder`，绕开 CPU 端 `mm21_to_nv12` 去块化 |

设备实测还发现第三处结构性差异：**主线 rkvdec 的 CAPTURE 是单平面**。
`rkvdec.c:101 rkvdec_fill_decoded_pixfmt()` 调用通用的 `v4l2_fill_pixfmt_mp()`
得到 `num_planes=1, bytesperline=width, sizeimage=width*height*1.5`，再把 colmv
（运动矢量）追加到 plane0。1080p H.264 的 strace 与该公式完全吻合：

```text
VIDIOC_G_FMT CAPTURE {w=1920,h=1088,NV12, plane_fmt=[{sizeimage=4177920,bpl=1920}], num_planes=1}
Y 2088960 + UV 1044480 + colmv 1044480 = 4177920        colmv=(1920/16)*(1088/16)*128
```

而 `V4l2VideoFrame::len()` 返回逻辑分量数（NV12=2），v4l2r 在 QBUF 前比对
`num_expected_planes()`（=1）后直接判 `NumPlanesMismatch`，ioctl 根本没发出去
（strace 里没有 `VIDIOC_QBUF`），错误又被 cros-codecs 的 `From` 实现吞成
`QueueError::BufferQueue`。补丁 0005 让这个错误可见，补丁 0006 做真正的支持：
`len()` 取驱动侧 plane 数、`V4l2MmapVideoFrame` 支持单平面并按其
`bytesperline × height` 切出 Y/UV（UV 之后还有 colmv，不能对半分），
`get_plane_size()/get_plane_pitch()` 仍按逻辑两个分量返回。

不改 `backend/v4l2/decoder/stateless.rs:134` 的 `stream_info.format = MM21`：
全仓仅此一处赋值、Importing 路径无人读取，且上游同行已注明
`TODO: Query the driver for the format`；等 D11 做 HEVC 后端时一并按驱动查询。

同期排除的替代方案：改用 `external/v4l2_codec2` 的解码组件。实测其解码器
不使用任何 `V4L2_CID_STATELESS_*`（`V4L2_CID_MPEG_VIDEO_*` 只出现在
`v4l2/V4L2Encoder.cpp`），即面向有状态/整码流接口，无法驱动主线 stateless
rkvdec，故仍走 cros-codecs。

## Risks / Trade-offs

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| STREAMON 写 codec SRAM 触发 SError panic | 内核直接 panic | 0005 修正运行时 PM 顺序；0xfdcc0000 在 RK3566 上仍不可访问，已用 0006 走驱动自带的 RAM RCB（1080p 需 124 KB，上游只声明 44 KB，SRAM 本就不足，列为后续性能项） |
| VDPU346 驱动未合入主线 | 后续修复需自行回移 | 固定 v6 补丁 + 本地 RCB 表；记录 patchwork id 与差异 |
| 4K 实时性受 CPU 拷贝上限约束 | 4K 30fps 达不到实时，带音频时播放器冻结 | 已实测单帧 45–50ms、约 20fps，CPU 拷贝约 27ms；11.7 目标降到约 30ms 并实测 fps ≥ 30，达不到则声明 4K@约 20fps 上限与降级策略（13.5） |
| 6.19 → 6.18 API 漂移 | 编译/运行失败 | 先整体回移目录再编译，逐项对齐 media 核心接口 |
| stateless C2 无 AOSP 先例 | DPB/重排序/时间戳长尾 | 先用 `ccdec` + fluster 验证解码正确性，再包 C2 |
| cros-codecs 无 HEVC V4L2 后端 | HEVC 不能立即交付 | H.264 先 MVP；HEVC 后端作为独立任务组，失败则转 GStreamer |
| cros-codecs 不在 17 release manifest | 无法直接同步/构建 | 优先 local manifest；不兼容则 vendor 副本 |
| `libgbm_sys` 可见性仍指向 `//system/desktop/cros-codecs` | `m libcros_codecs` 直接被 Soong 拒绝 | 以 `vendor/6xyun/source/patches/aosp/external/minigbm/0002` 补丁修正；已验证 patch 幂等 |
| crate 版本差异（drm 0.12→0.15、nix 0.28→0.29、v4l2r 0.0.5→0.0.7） | 预期编译失败 | 逐符号核对后确认兼容：nix 0.29 无删除项、drm 仅测试代码使用、zerocopy derive 仍可用、v4l2r 只有新增；无需改源码 |
| Rust ↔ C++ 边界 | 组件集成复杂 | 只暴露最小 C ABI（create/queue/dequeue/flush/destroy）；C2 组件保持 C++ |
| cros-codecs V4L2 帧是 mmap 帧 | 首版无法零拷贝 | 首版拷贝路径；二期扩展 dma-buf 导出或导入 C2 缓冲 |
| NV15 → 8bit YV12 | RGA2 硬件 10bit unpack（需驱动补丁 0003） | 10bit 主路径；RGA 失败回退 CPU-NV15 |
| 解码拖垮编码 | 投屏/录屏受影响 | 解码组件独立初始化与线程；失败不注册；并发验证 |

## Migration Plan

1. 用 mainline master 的 rkvdec 目录整体替换 6.18 旧目录，编译通过；
2. 应用 VDPU346 v6 与 DT（含读缓存、400 MHz），加载模块，确认 `/dev/video*` 与格式枚举；
3. 引入 cros-codecs（已核对 crate 兼容，修 `libgbm_sys` 可见性），用 `ccdec` 解 1080p H.264，确认显示顺序与时间戳；
4. 新增 C2 组件（C++ + C ABI shim，拷贝路径）与清单条目，MediaCodec 验收 H.264；
5. 补 HEVC V4L2 后端（controls + backend），用 `ccdec`/fluster 验证 1080p HEVC，再打开清单；
6. 按 TRM 落地 `vdpu346_rcb_sizes`，单独验证 4K；
7. 零拷贝与并发/挂起/错误加固；
8. 回退：不加载模块、删除清单条目 → 软件解码；HEVC 失败时只保留 H.264；MPP 另立变更。

## Open Questions

- cros-codecs 已确认用 local manifest 引入即可：源码与树内 crate 兼容，无需 vendor 副本。
- HEVC V4L2 后端的 controls 语义与 rkvdec 的匹配度：在 1080p HEVC 子任务中用 `ccdec`/fluster 验证；不成立时触发 GStreamer 备选。
- cros-codecs 的 V4L2 帧是 mmap 帧，零拷贝需扩展 dma-buf 导出或导入 C2 缓冲；在二期决定。
- ~~NV15 用 RGA 还是 libyuv~~：按 SoC 规格选择 RGA2 硬件解包（数据手册 §1.2.10），
  CPU 解包仅作 fallback；不再考虑 P010/10bit Surface 直出。
- VDPU346 的 VP9 主线补丁何时成熟；作为可选后续，不阻塞本变更。
- 4K 上限按 4096x2304 还是只声明到 4096x2160；以实际片源与内存测试结果为准。
- **4K 实时性纳入本变更范围（2026-12-03 结论更新）**：4K “只出首帧/卡住、UI 不冻、暂停再继续能出约 1 秒”**不是** SurfaceFlinger / RenderEngine / drmhwc / VOP2 的显示合成问题。实测 4K 15fps（带音频）能正常播放、4K 30fps（无音频）只卡帧不冻结，证明显示链路（CLIENT 合成、GPU 缩放、drmhwc 提交、VOP2 扫描输出）本身可用。根因是 **4K 解码吞吐只有约 20fps，低于片源 30fps**；播放器按音频时钟丢弃/停等晚帧，带音频时表现为画面冻结，暂停/继续重置 A/V 时钟后恢复约 1 秒。
  - 因此 4K 实时性（单帧 < 33ms、`profile` fps ≥ 30，目标 35+）由本变更负责，落地任务见 11.2（已实证的 DMABUF 优化）、11.7（shim 直接写 GraphicBlock，消除第二段 4K 拷贝）与 13.x（4K 验收与能力边界）。
  - **4K 上屏与能力边界**：显示链路已证明可用（4K 15fps 正常播放、4K 30fps 无音频不冻结）；本变更负责 4K 解码实时性，实际帧率上限与降级策略也在此定义，不再另立显示专题。
  - 历史判断（**已证伪**）：曾认为 4K 卡顿归属显示/合成链路、不在本变更范围；该判断已被上述两项实测证伪。