# Proposal

## Why

OrangePi-3B（RK3566）目前只能通过 APEX 里的软件解码器播放视频：1080p 尚可，4K H.264/HEVC 在 4×Cortex-A55 上 CPU 占满、掉帧明显。RK3566 自带 4K 解码块 VDPU346（rkvdec2），但 6.18 主线没有对应驱动，AOSP 的 `external/v4l2_codec2` 又只支持有状态 V4L2，无法直接复用。

因此本变更走**主线 stateless 路线**：回移 mainline master 的 rkvdec 重构与仍未合入主线的 VDPU346 v6 补丁，补齐设备树、模块与 KMI；用户态引入 AOSP `system/cros-codecs` 并新增 stateless Codec2 解码组件。先交付 1080p H.264，再补 HEVC 的 V4L2 后端交付 HEVC，4K 作为同一变更内的最后阶段。

## What Changes

- **内核驱动**：将 `drivers/media/platform/rockchip/rkvdec/` 从 6.18 的 rk3399 一代回移到 mainline master 的 VDPU381/VDPU383 重构（含 `rkvdec-cabac`、HEVC、RCB/SRAM），再应用 VDPU346 v6 补丁（含读缓存配置与 400 MHz 时钟）。
- **uAPI 回移**：6.18 缺少 HEVC EXT SPS RPS 控件，需回移两个 CID、两个控件类型、结构体与 `v4l2-ctrls` 支持。
- **RCB 对齐**：VDPU346 v6 仍直接复用 `vdpu381_rcb_sizes`，与 RK3568 TRM V1.1 Part2 §10.4.8 Table 10-9 的尺寸不符。新增 `vdpu346_rcb_sizes`，按 TRM 取值并对 H.264/HEVC 折中；这是正确性对齐与 SRAM 优化，4K 的主因则是 v6 的读缓存与时钟修复。
- **设备树**：在 `rk356x-base.dtsi` 补 `sram@fdcc0000`、`vdec@fdf80100`（link/function/cache）、`vdec_mmu@fdf80800`（主线 `rockchip,rk3568-iommu`），板级 dts 打开，默认 `disabled`。
- **内核配置与交付**：`CONFIG_VIDEO_ROCKCHIP_VDEC=m`；因 GKI 未内建 `V4L2_H264`/`V4L2_VP9`，把 `v4l2-h264.ko`、`v4l2-vp9.ko` 一并登记进模块清单与加载顺序；按构建结果补 `gki/aarch64/symbols/6xyun`。
- **用户态解码栈**：引入 AOSP `system/cros-codecs`（Rust，BSD-3）作为 stateless 解码引擎。它已支持 H.264/VP8/VP9/AV1 的 V4L2 后端，但 HEVC 只有 VA-API 后端，因此本变更需补 `h265/v4l2.rs` 与 `controls/h265.rs`；`system/cros-codecs` 不在 Android 17 release manifest 中，需通过 local manifest 引入或 vendor 到厂商目录。先启用 `ccdec` 验证内核，再写 C2 组件。
- **Codec2 组件**：基于 `frameworks/av/media/codec2/components/base` 新增 `c2.rkvdec.avc.decoder` 与 `c2.rkvdec.hevc.decoder`，并入现有 `android.hardware.media.c2-service-6xyun`；首版走 CAPTURE → C2 graphic block 的拷贝路径，零拷贝作为后续优化。
- **系统接入**：`media_codecs_c2.xml` 增加 Decoders 段；补 seccomp、sepolicy 与 `/dev/media*`、`/dev/video*` 权限；软件解码器保持可用作为回退。
- **验证**：先用 `v4l2-ctl`/`v4l2-compliance`/`ccdec` 验证内核，再用 MediaCodec 与播放器验证 1080p，最后单独攻 4K。

明确不做：

- 不引入厂商 MPP/`mpp_service` 栈；MPP 仅作为本变更失败时的备选，另立变更处理；
- 不在本变更内实现 VP9/AV1（VDPU346 的 VP9 支持仍在主线 WIP）；
- 不做 secure decode、HDR；10bit 已在 11.4 补齐（1080p Main10 平滑、4K Main10 按 RGA 边界声明）；NV15 零拷贝直出另立 `orangepi-3b-nv15-direct-scanout`；
- 不修改 `media.c2.hal.selection`，不牺牲现有软件编解码器；
- 不升级板级内核版本，回移以补丁序列随板级维护。

## Capabilities

### New Capabilities

- `kernel/video-decoder`：VDPU346/rkvdec2 的设备树资源、stateless 驱动回移、RCB 尺寸、模块交付与 KMI 契约。
- `device/video-decoder`：stateless Codec2 解码组件、MediaCodec 枚举与能力声明、零拷贝/回退策略与验收契约。

### Modified Capabilities

（无）

## Impact

- 内核：`kernel-6.18/common/drivers/media/platform/rockchip/rkvdec/`（整体替换/回移）、`rk356x-base.dtsi`、板级 dts、`orangepi3b_gki.fragment`、`common/BUILD.bazel`、`gki/aarch64/symbols/6xyun`。
- 厂商实现：`system/cros-codecs`（已通过 local manifest 固定引入）、`vendor/6xyun/source/hardware/media/codec2/`（解码组件与服务注册）。
- 构建适配：`system/cros-codecs` 来自 AOSP main。已逐符号核对 `nix 0.29`/`drm 0.15`/`zerocopy 0.8.39`/`v4l2r 0.0.7`，源码无需改动；只需用补丁修正 `external/minigbm` 中 `libgbm_sys` 的可见性路径。
- 设备配置：`vendor/6xyun/product/orangepi_3b/` 的 `media_codecs_c2.xml`、sepolicy、ueventd。
- 补丁留档：`vendor/6xyun/source/patches/kernel/rkvdec-vdpu346/`（上游 v6 原始补丁 + 本地汇总补丁 + 本地 RCB 表）。
- 风险：VDPU346 系列未合入主线；stateless C2 在 AOSP 无先例，DPB/重排序/时间戳是主要长尾。