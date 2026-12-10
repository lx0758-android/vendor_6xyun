# Proposal

## Why

RK3566 的 VOP2 Cluster 平面**只接受 AFBC**（线性缓冲在 RK3568 上被驱动拒绝），而当前 gralloc 永远分配线性缓冲、HWC 只比较 fourcc、不认 modifier，导致这个平面实际上不可用，GPU 合成产生的读写带宽也没有任何压缩。上游已用 Panfrost + Weston 在 RK356x 上实测过 `GPU 写 AFBC → VOP2 overlay 扫描`（modifier `BLOCK_SIZE_16x16|YTR|SPARSE`），说明硬件通路成立，缺的只是 Android 用户态接入。

## What Changes

- **探针先行**：新增 debug-only 的 `afbc_scanout_test`，验证 Mesa 是否 advertise AFBC、minigbm 分配布局是否可被 Panfrost 写入并被 VOP2 扫描、以及"只开 Cluster 平面（关主平面）"能否出图；结果决定后续实现细节。
- **gralloc**：`minigbm` rockchip 后端在"格式为 4bpp RGB、宽度 ≤2560 且为 4 的整数倍、用途为 GPU 渲染目标（应用窗 `SCANOUT|RENDERING|TEXTURE` 或客户合成目标 `RENDERING|TEXTURE`）、无任何 `BO_USE_SW_*`/`LINEAR`/`CURSOR`/`PROTECTED`/视频/相机用途"时分配 AFBC；其余路径保持线性。带 AFBC 的缓冲不可被 CPU 映射。
- **HWC**：`drm_hwcomposer` 解析平面 `IN_FORMATS` blob，按 `(fourcc, modifier)` 联合校验；AFBC 层只落到 AFBC 平面（Cluster），线性层不落到 Cluster；无 `IN_FORMATS` 时保持原有行为。只有一个 AFBC 平面时，对多个 AFBC 层做确定性仲裁并把其余层合成进去。
- **视频解码 AFBC 输出**：把 VDPU346（vepu34x）的 AFBC_V2 输出从 Rockchip MPP 移植到主线 rkvdec（`fbc_e`、header stride、payload 偏移、YU08/YU10 捕获格式、4 行垂直偏移），并由 cros-codecs/Codec2 协商 AFBC 输出；不支持时回退 NV12/NV15。
- **视频编码 AFBC 输入**：把 VEPU540 的 AFBC 输入（`afbcd_en`、FBC stride/offset）移植到主线 rkvenc，覆盖 YUV420/YUV422（相机、转码）与 RGB（录屏客户端目标）输入；由 v4l2_codec2 零拷贝提交，不支持时回退线性 NV12/NV12M/ABGR32。
- **相机/ISP AFBC_V1**：ISP 输出的 AFBC_V1（4:2:0/4:2:2）必须能被 VOP2 直接扫描或作为编码器 AFBC 输入；ISP 驱动必须声明布局，未就绪时相机链路回退线性 YUV（主线 ISP v2.1 当前为 WIP，作为相机 bring-up 的前置依赖）。
- **4:2:2 AFBC**：支持 YUYV/Y210 的 AFBC 显示扫描与 GPU 采样（modifier `16x16|SPARSE`，无 YTR），用于相机链路。
- **RGA**：RK3566 的 RGA2 不支持 AFBC（官方能力表：AFBC 仅 RGA2-Pro/RK3576 与 RGA3/RK3588）。系统 MUST 让 RGA 显式拒绝 AFBC 输入，并改用 VOP2 缩放/扫描或 GPU 合成，MUST NOT 静默把压缩数据当线性处理。
- **4px 约束**：RK3566/8 的 AFBC 源矩形必须 4 像素对齐，HWC 侧加准入保护；视需要把上游"Enforce AFBC source alignment"补丁 backport 到板级内核。
- **回退**：复用 minigbm 的 `MINIGBM_DEBUG=nocompression` 作为总开关；任一环节失败时回到全线性路径，行为与当前一致。
- **不做**（本变更外）：Mesa 源码改动（YUV AFBC 采样沿用已有实现）、NV15 直出路径改动、内核 4px 对齐补丁（由 HWC 准入与 gralloc 宽度约束覆盖）、RGA 硬件 AFBC（硬件不支持）。

## Capabilities

### New Capabilities

- `device/framebuffer-compression`：定义 AFBC 缓冲的分配准入、CPU 访问限制、HWC 平面选择、失败回退与可观测性，使压缩缓冲只出现在明确支持它的路径上。

### Modified Capabilities

- `device/gpu-stack`：扩展为"AFBC（含 YUV AFBC）也必须能被 GPU 导入并渲染/采样，同时保留线性回退"。
- `kernel/display-stack`：新增 AFBC 扫描出图的契约（Cluster 平面、4px 源对齐、YUV AFBC、不支持的组合回退线性且不出现花屏或挂起）。
- `device/video-decoder`：解码输出增加 AFBC（YU08/YU10）能力与 GPU/显示消费要求，保留线性回退。
- `kernel/video-decoder`：VDPU346 增加 AFBC_V2 捕获格式、布局公式与垂直偏移上报。
- `device/video-encoder`：编码输入增加 AFBC YUV420 零拷贝能力与回退。
- `kernel/video-encoder`：VEPU540 增加 AFBC 输入配置与不支持格式的拒绝。

## Impact

- **图形栈**：`external/minigbm`（RGB/YUV/4:2:2 AFBC 分配策略与布局）、`external/drm_hwcomposer`（`IN_FORMATS`、modifier、平面仲裁），以 `vendor/6xyun/source/patches/aosp/` 补丁形式落地；
- **视频栈**：`kernel rkvdec`（AFBC_V2 输出）、`kernel rkvenc`（AFBC 输入）、`cros-codecs`/Codec2 与 `external/v4l2_codec2`（格式协商与零拷贝）；
- **相机栈**：ISP v2.1 驱动（AFBC_V1 输出，主线 WIP）、VICAP/CSI、相机 HAL 的格式协商与回退；
- **内核**：VOP2 已支持 AFBC（含 YU08/YU10），无需改；rkvdec/rkvenc 需要新增 AFBC 支持（补丁 + 板级内核）；
- **测试资产**：`afbc_scanout_test` 扩展 YU08/YU10 与编码输入矩阵；
- **不在影响范围**：SurfaceFlinger 合成策略本身、Secure/Protected 路径、RGA 硬件 AFBC。
