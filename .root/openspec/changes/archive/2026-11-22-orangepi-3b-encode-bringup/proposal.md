# Proposal

## Why

设备目前只能通过投屏做远程调试，而 scrcpy 走 MediaCodec 时只能选到 APEX 里的软件编码器 `c2.android.avc.encoder`：1080p 在 4×Cortex-A55 上占用大量 CPU，画面卡顿，直接影响调试效率。

硬件编码的现状与可用路径（均已按源码核实）：

- 主线的 Hantro 驱动绑定 `rockchip,rk3568-vepu`（VEPU121），但 `rk3568_vepu_variant.codec` 只有 `HANTRO_JPEG_ENCODER`，H.264 编码没有实现；
- RK3566 还有一块 RKVENC（VEPU540，`0xfdf40000`），是厂商实际使用的 1080p60 编码器，主线既无驱动也无设备树节点；
- 2026-11 出现了按 6.18 编写的 RKVENC v1 **stateful V4L2** 驱动（binding 明确包含 `rockchip,rk3568-rkvenc`），已在 OpenWrt 的 `patches-6.18` 中携带并在 RV1126 上长期运行；
- 树内 `external/v4l2_codec2` 自带 stateful 编码组件 `c2.v4l2.avc.encoder`，其输入格式（NV12/NV12M）、码流格式（H.264）与控件（`BITRATE`、`GOP_SIZE`、`FORCE_KEY_FRAME`、`ENC_CMD_STOP`）与该驱动逐条对齐。

因此可以在不引入厂商 MPP 私有栈的前提下，用标准 V4L2 + 树内 Codec2 组件完成硬件编码。

## What Changes

- **内核驱动**：回移 RKVENC v1 的 DT binding、stateful V4L2 编码驱动与 OPP/调频支持；跳过 RV1126 专用的设备树与 NPU 绑定部分。
- **设备树**：在 RK356x SoC dtsi 中补 `rkvenc` 与 `rkvenc_mmu` 节点（`0xfdf40000` / `0xfdf40f00`，`RK3568_PD_RKVENC`），板级 dts 打开节点并配置三路时钟与复位。
- **内核配置**：板级 fragment 开启 `CONFIG_VIDEO_ROCKCHIP_RKVENC=m`，模块登记进 `_ORANGEPI3B_MODULE_OUTS`，随厂商启动镜像交付。
- **Codec2 组件**：复用 `external/v4l2_codec2` 的编码实现，封装成 AIDL Codec2 store（`c2.v4l2.avc.encoder`、`c2.v4l2.hevc.encoder`）；对上游的改动以补丁形式保存在 `vendor/6xyun/source/patches/aosp/`，上游目录保持干净，便于 fetch/rebase。不引入 `libmpp`，不改 `media.c2.hal.selection`。
- **输入格式**：驱动额外支持 `V4L2_PIX_FMT_ABGR32` 并配置硬件 CSC；Codec2 优先请求 `ARGB` 输入，格式一致时零拷贝，省掉 libyuv 的 CPU 转换。驱动不支持时自动回退到 NV12M/NV12。
- **系统接入**：新增 `media_codecs_c2.xml` 声明 H.264 与 HEVC 硬件编码器；补 `/dev/video*` 的 ueventd 与 sepolicy 标签。
- **HEVC 编码**：驱动已在同一 capture 格式表中声明 `V4L2_PIX_FMT_HEVC`，HEVC 只是用户态扩展：新增 `c2.v4l2.hevc.encoder`、`configureH265()` 与 HEVC CSD 提取，不新增内核改动。
- **验证**：先用无框架 V4L2 工具确认能出合法 H.264 与 HEVC，再用 scrcpy 指定组件做功能与性能对比。

明确不做：

- 不在本变更实施厂商 MPP/`mpp_service` 栈；仅当 rkvenc 路线在 RK3566 上无法出流或画质不达标时，另立变更转 MPP；
- 不做 10bit、secure encode、ROI、B 帧；
- 不修改 `media.c2.hal.selection`，不牺牲现有软件编解码器；
- 不追求上游化，驱动以补丁序列形式随板级内核维护。

## Capabilities

### New Capabilities

- `kernel/video-encoder`：RKVENC 的设备树节点、驱动模块、内核配置与调频契约。
- `device/video-encoder`：硬件编码在 MediaCodec 中的分派、回退与能力声明契约。

## Impact

- 内核：板级 fragment、`rk356x-base.dtsi` 与板级 dts、`drivers/media/platform/rockchip/rkvenc/`（回移）、模块清单与 KMI。
- 厂商实现：`vendor/6xyun/source/hardware/media/codec2/` 下的 AIDL store、usage 覆盖，以及 `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/` 的本地补丁。
- 设备配置：`vendor/6xyun/product/orangepi_3b/` 的 `media_codecs_c2.xml`、sepolicy、ueventd。
- 风险：该驱动为 2026-11 的 RFC，1080p 的 stride/对齐尚未实机验证；需要以回退矩阵保证编码失败时系统仍可使用软件编码。
