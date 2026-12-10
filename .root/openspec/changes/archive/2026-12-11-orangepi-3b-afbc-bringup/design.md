# Design

## Context

本设计基于对当前代码与上游证据的摸底（proposal 的 Why 已说明动机）：

- 内核侧：AOSP 6.18 的 VOP2 已支持 AFBC。RK3566 走 `rk3568_vop_win_data`，Cluster 窗口声明 `format_modifiers_afbc`（`rockchip_vop2_reg.c:203,661,677`），`format_mod_supported` 已注册，`rockchip_drm_fb.c:51` 调用 `drm_gem_fb_afbc_init()`。RK3568 的 Cluster 窗口**只接受 AFBC、不接受 LINEAR**（`rockchip_drm_vop2.c:388-400`），显式支持 `16x16|SPARSE|YTR`。注意 RK3566 上 Smart1/Esmart1/Cluster1 被 `vop2_is_mirror_win()` 判为 mirror 窗口，只注册 3 个平面（Smart0/Esmart0 primary + Cluster0 overlay），实测 `IN_FORMATS` 也只看到 Cluster0 带 AFBC。
- 用户态分配：minigbm 的 rockchip 后端已有 AFBC 实现（`external/minigbm/rockchip.c:47-78`，宽度上限 2560），但 Android 分配路径 `cros_gralloc_driver.cc:291` 调 `drv_bo_create()`，落到 `rockchip.c:220` 的 `rockchip_bo_create()` 硬编码 `{LINEAR}`，因此**当前永远不会分配 AFBC**。
- 合成：`drm_hwcomposer` 的 `DrmPlane::IsFormatSupported()`（`drm/DrmPlane.cpp:347`）只比较 fourcc，不解析 `IN_FORMATS`、不校验 modifier；`DrmFbImporter.cpp:65-85` 会正确传 modifier。平面分配按 `GetUsablePlanes()` 顺序（primary → overlay），test commit 失败时 `GenericCompositionPlanner` 回退为全 CLIENT 合成。
- GPU：Mesa Panfrost 原生广告 `16x16|SPARSE|YTR`（`src/panfrost/lib/pan_format.h:27`），AFBC RGB 不是 `external_only`（`pan_screen.c:451`），因此可作渲染目标；Android EGL 给应用窗设置 `GRALLOC_USAGE_HW_RENDER`（`external/mesa3d/src/egl/drivers/dri2/platform_android.c:335-344`）。
- 布局：内核最小尺寸按 `ALIGN(header,64)` 校验（`drm_gem_framebuffer_helper.c:26-28,572`），Mesa 按 `ALIGN(header,128)` 推导 body（`pan_afbc.h:361-387`），minigbm 按 `ALIGN(header,1024)` 留 padding（`rockchip.c:76-78`）。Mesa 对 AFBC 不做 strict import，忽略传入的 stride/offset（`pan_resource.c:325-400`、`pan_mod.c`），因此 minigbm 的额外 padding 只是浪费空间。
- 上游实测：2025-12 的 dri-devel 讨论给出了 RK356x 上 `ARGB8888 + modifier 0x800000000000051`（即 `16x16|YTR|SPARSE`）由 Cluster overlay 扫描的日志，证明"Panfrost 写 AFBC → VOP2 扫描"成立。同系列还确认 RK3566/8 的 AFBC 源矩形必须 4 像素对齐。
- 约束：不允许改上游工作树，改动只能落在 `vendor/6xyun/product`、`vendor/6xyun/source`，AOSP/内核改动走 `vendor/6xyun/source/patches/`；Agent 不执行编译、不操作设备。

## Goals / Non-Goals

**Goals:**

- 用一次探针把 AFBC 的硬件/驱动/GPU 契约钉死，给出可复用的验证资产。
- 让 GPU 渲染目标（应用窗与客户合成目标）走 AFBC，并由 HWC 正确落到 Cluster 平面直接扫描。
- 让视频解码输出 AFBC（YU08/YU10）、视频编码接受 AFBC 输入（YUV420 8bit），
  覆盖解码→显示、解码→编码等零拷贝链路。
- 任何不满足条件的路径都安静回退线性，行为与当前一致。
- 建立可关闭、可观测、可回归的接入方式（开关、日志、验收矩阵）。

**Non-Goals:**

- 不压缩截图/区域采样。
- 不改 SurfaceFlinger 合成策略本身、不改 Mesa 源码、不动 NV15 直出路径（AFBC 是并行选项）。
- 不做 RGA 硬件 AFBC（RK3566 的 RGA2 不支持，只能拒绝/回退）。
- 不追求多屏并发下的 AFBC 性能极限（只要求正确性与不干扰）。
- 相机/ISP 的 AFBC_V1 与 4:2:2 输出依赖 ISP v2.1 主线驱动，未就绪时不验收。
- **RGB AFBC 编码输入不做**：VEPU541 仅支持私有 V2，Panfrost/Mesa 只输出标准
  ARM AFBC，无法生成 V2；驱动拒绝 `AB08`，录屏/UI 编码回退线性 RGBA。
- 4:2:2 AFBC 编码输入依赖 ISP V1 422 或解码器，GPU/合成不可用。

## Decisions

### D1：探针先行，四个 gate 决定实现细节

新增 debug-only 的 `afbc_scanout_test`（仿 `source/hardware/display/test/nv15_scanout_test.c`），一次运行验证：

| Gate | 检查 | 失败后的既定方案 |
|---|---|---|
| G0 | `eglQueryDmaBufModifiersEXT` 对 `ABGR8888/ARGB8888` 是否列出 `0x...51` | 说明 Panfrost 在该设备未启用 AFBC，终止接入 |
| G1 | minigbm 按 AFBC modifier 分配的缓冲能否被 Panfrost 写入并被 VOP2 扫描 | 改 minigbm 的 body 对齐常量到探针得到的值 |
| G2 | 只开 Cluster 平面（主平面关闭）能否出图 | HWC 对"底层 AFBC"改走 GPU 合成（文档化降级，不改 spec） |
| G3 | 颜色与几何是否正确（四象限、非 16 对齐宽度、边缘列） | 若 R/B 互换，优先查 HWC 格式映射与驱动的 RB_SWAP 使用 |

探针要打印：`IN_FORMATS` 矩阵（格式×modifier×平面）、EGL modifier 列表、每次提交的 modifier/pitch/offset、以及实际生效的平面。

替代方案：直接改 gralloc 上设备试错。被否决——无法区分"分配布局错"与"平面选择错"，返工成本更高。

### D2：压缩 GPU 渲染目标（应用窗 + 客户合成目标）

准入条件（精确到 use_flags，按 2026-12-08 设备实测定义）：

```text
格式 ∈ {ABGR8888, XBGR8888, ARGB8888, XRGB8888}   # 4bpp RGB
width <= 2560 且 width % 4 == 0
use_flags 必须包含 RENDERING|TEXTURE，且只允许额外带 SCANOUT / CLIENT_TARGET
   应用窗:       SCANOUT|RENDERING|TEXTURE                  (0x25)
   客户合成目标: SCANOUT|RENDERING|TEXTURE|CLIENT_TARGET   (0x100025)
禁止: LINEAR / SW_* / CURSOR / PROTECTED / VIDEO_* / CAMERA_* / RENDERSCRIPT / FRONT_RENDERING
```

实测 Android 下发的 usage：应用窗缓冲是 `0x25`（`HW_COMPOSER|HW_RENDER|HW_TEXTURE`）；
SF client target 由 `FramebufferSurface` 分配，consumer usage 为
`HW_FB|HW_RENDER|HW_COMPOSER`，BufferQueue 分配时把 consumer 位 OR 进 producer
usage，因此转换后同样带 `SCANOUT`，实测也是 `0x25`，无法靠 SCANOUT 区分。
本变更把 `GRALLOC_USAGE_HW_FB` 映射成独立的 `BO_USE_CLIENT_TARGET`，作为
client target 的判别位；截图/区域采样带 `SW_READ_OFTEN`（实测 `0x224`）；
视频解码带 `HW_VIDEO_DECODER`。因此"GPU 目标位 + 白名单额外位"正好圈定
应用窗与客户合成目标，同时排除 CPU 访问与视频路径。

本变更内先验证应用窗（A1），再放宽到客户合成目标（A2）；两者共用同一套 gralloc
准入与 HWC modifier 校验，不拆成独立变更。客户合成目标为 AFBC 时它就是最底层，
探针已实测 cluster-only 可正常出图，因此不需要额外的平面策略特判。

### D3：分配策略放在 minigbm 后端，而不是 cros_gralloc

在 `rockchip.c` 的 `rockchip_bo_create()` 里按 `bo->meta.use_flags` 选择 `{AFBC, LINEAR}` 列表并调用 `rockchip_bo_create_with_modifiers()`。理由：所有信息（格式、宽度、use_flags）在后端已具备；改动集中在一个文件；GBM 显式传 modifier 的旧路径保持不变。

替代方案：改 `cros_gralloc_driver::allocate` 传 modifier。被否决——会把 Android usage 语义继续向通用 gralloc 层扩散，且触点多。

### D4：HWC 解析 `IN_FORMATS`，按 `(fourcc, modifier)` 校验

`DrmPlane::Init()` 读取平面 `IN_FORMATS` blob 并缓存 (format, modifier) 集合；`IsValidForLayer()` 在原有 fourcc 判断之外再比对 `bi->modifiers[0]`。没有 `IN_FORMATS` 时保持旧行为（只比 fourcc），保证其它平面/设备不受影响。

替代方案：在 HWC 里硬编码"RK3566 的 Cluster 只支持 AFBC"。被否决——违反"不绑定具体硬件"的项目约束，也不可复用。

平面顺序无需改动：`GetUsablePlanes()` 先 primary 后 overlay，`IsValidForLayer()` 会把 AFBC 层跳过线性平面、把线性层跳过 Cluster。唯一需要额外审视的是"AFBC 层成为最底层时是否只用 Cluster"（见 G2 与风险表）。

### D5：布局对齐常量不动

minigbm 的 1024 只是 padding，Mesa 与（据上游实测推断）VOP2 都从 header 尺寸推导 body 起点，因此无需修改。探针 G1 若证伪，则把常量改成探针测得的值，属单行改动。

### D6：4px 对齐做双保险

- HWC 侧：AFBC 层要求 `src_w % 4 == 0`，否则该层不走 Cluster（回退 GPU 合成）。
- 内核侧：把上游 `[PATCH v2 5/8] drm/rockchip: vop2: Enforce AFBC source alignment` 放进 `vendor/6xyun/source/patches/kernel/`，把当前静默 `ALIGN_DOWN` 改为显式拒绝。视探针与回归结果决定是否本期落地。

### D7：回退开关复用既有机制

MVP 用 minigbm 已有的 `MINIGBM_DEBUG=nocompression`（`drv.c:130-131`）作为总开关，通过 init 的 `setenv` 生效；如后续需要运行时开关，再加 `ro.vendor.gralloc.afbc`（vendor 补丁）。不引入新的 property 命名空间，除非确有需要。

### D8：所有上游改动只走补丁目录

- `vendor/6xyun/source/patches/aosp/external/minigbm/`：AFBC 准入策略；
- `vendor/6xyun/source/patches/aosp/external/drm_hwcomposer/`：`IN_FORMATS` 与 modifier 校验；
- `vendor/6xyun/source/patches/kernel/`：可选的 4px 对齐补丁。

每个补丁沿用现有规范（`From`/`Subject` + 中文说明 + 验证方式），并保证 `python3 vendor/6xyun/.hook/patches.py` 幂等。

### D9：解码 AFBC 走"移植 MPP 寄存器配方到主线 rkvdec"

新增 YU08/YU10 捕获格式（V4L2 新 fourcc 或厂商扩展），按 MPP 的
`fbc_e`/header stride/payload offset 配方编程；缓冲大小与 `offset_y` 由驱动计算并
上报。保留 NV12/NV15 线性输出，消费者不支持 AFBC 时回退。理由：硬件能力明确、
MPP 是现成参考；不做"另立变更"，直接在本变更内交付。

### D10：编码 AFBC 输入本变更只交付 YUV420 8bit（V2），其余另立项

VEPU540 支持 AFBC_V1/V2 输入，MPP 已实现 `afbcd_en`/FBC stride/offset。本变更的启用范围：

- **已实现并上机验证**：解码器输出的 AFBC_V2 YUV420 8bit（`YU08`，HAL `0x160`），
  解码→编码零拷贝转码 150 帧通过；
- **实现但不在本变更验收**：AFBC_V1 `YV08`（HAL `0x162`，相机/ISP），编码器侧
  约定与回退点已保留；
- **不做**：RGB AFBC —— VEPU541 仅支持私有 V2，本项目 GPU（Panfrost/Mesa）只输出
  标准 ARM AFBC，无法生成 V2；驱动拒绝 `AB08`，回退线性 RGBA。
- **受限**：YUV422 AFBC 依赖 ISP V1 422 或解码器，GPU/合成不可用。

MPP 的 vepu541/540 HAL 按 `MPP_FRAME_FMT_IS_FBC()` 置 `afbcd_en`，且禁止 FBC 与
mirror/rotation 同时使用。主线 rkvenc 需移植 AFBC 输入并保留线性回退。

### D11：AFBC 布局按格式族区分，且只有实测对齐的格式才能自动启用

- **RGB 布局**：modifier `16x16|YTR|SPARSE`，按格式位深分 2bpp（565）、3bpp（888）、
  4bpp（8888/2101010），body 大小与 header stride 按 bpp 计算（minigbm 已泛化）；
- **YUV 布局**：modifier `16x16|SPARSE`（不带 YTR/SPLIT），header stride `ALIGN(width,64)`，
  payload 偏移 `ALIGN(hdr*(ver+16)/16, 4096)`，总大小 = payload + body，覆盖
  YU08/YU10 与 4:2:2（YUYV/Y210）；
- **10-bit UI**：`ABGR/XBGR2101010` 复用 4bpp 布局；内核 `formats_cluster[]`
  补了 `ARGB/ABGR2101010`（补丁 `kernel/rockchip-drm/0003`，为
  `RGBA_1010102` 预备，当前不自动启用），线性组合也已注册。

**自动准入仍只保留 8888 族**。2026-12-08 实测（同一固件、同一探针）：

| 格式 | GPU 写入/自检 | VOP2 扫描 |
| --- | --- | --- |
| 8888 族 | pass | 正常 |
| RGB565 | pass | 花屏 |
| BGR888 | pass | 上下颠倒 |
| ABGR2101010 | pass | 上下颠倒（内核 0003 已允许上 Cluster，暂不自动准入） |
| XBGR2101010 | FBO 不完整（0x8cd6） | 无法提交 |

也就是说，当前 Mesa 的写布局与 VOP2 的 16/24/10-bit AFBC 解码没有对齐。布局公式
（尺寸/stride）只是必要条件，像素内的 subblock 顺序/YTR 应用方式才是充分条件；
在定位前自动分配这些格式会"成功但显示错误"，必须回退线性。探针保留显式
`--modifier` 入口，供后续对比实验。

### D12：单一 AFBC 平面仲裁与 RGA 拒绝

RK3566 只有 Cluster0 能 AFBC 扫描，仲裁按“能力优先 + 源带宽分数”：

- YUV AFBC（解码器/相机）在 Mesa strict import 下 GPU 不能采样，必须 device；
- 没有 YUV AFBC 时，可 device 的 RGB AFBC 层按 `源宽 × 源高 × bpp` 选最大的一层；
- 多个 YUV AFBC 是生产者约束冲突，HWC 只记录 warning 并回退原逻辑，要求
  解码器/相机改为线性；
- 任何方案先过 `TestComposition()`，并打印层号/format/源尺寸/score/原因。

RGA2 显式拒绝 AFBC，改用 VOP2 缩放/扫描或 GPU 采样。

### 编码 RGB / 4:2:2 AFBC：RGB 不可行（2026-12-11）

VEPU541 对 RGB AFBC 仅支持 Rockchip 私有的 V2 规格（payload offset 在 header
首地址前 32 位）。本项目 GPU（Panfrost/Mesa）只输出标准 ARM AFBC，无法生成 V2
输入缓冲；标准 ARM AFBC 直接编码会 `RKVENC encode timed out`（`afbc_rgb_encode_test`
实测）。

处理：驱动识别 `AB08` 但 `s_fmt` 返回 `-EINVAL`、`try_fmt` 回退 `ABGR32`；
录屏/UI 编码走线性 RGBA（硬件 CSC）；探针保留作未来 V2 验证入口。

4:2:2 编码输入同样只能用私有 V2：生产者只能是 ISP（V1 422）或解码器。

## 实测记录（2026-12-08，RK3566 / DSI 800×480）

`afbc_scanout_test` 已在设备上运行，Phase C 的结论：

- **G0 pass**：Mesa 为 `AB24` 列出 8 个 modifier，包含 `0x0800000000000051`，`external_only=0`。
- **G1 pass**：minigbm rockchip 后端分配出 `stride=3200/5120`、`offset=0` 的 AFBC 缓冲；`drmModeGetFB2` 回读 modifier/格式与请求一致。
- **G3 pass**：800×480、1280×720、796×480 三组尺寸的 GPU 读回均 0 处不匹配。说明 minigbm 的 1024 body padding 与 Mesa 的 128 推导并存无害（两者都从 header 尺寸推导 body，padding 只是浪费空间），D5 无需改布局。
- **G2 SCANOUT pass**：提交到 VP1 + Cluster0 后，`vop2/summary` 显示 `Cluster0-win0: ACTIVE`、`format: AB24[AFBC]`、`zpos: 1`、`src/dst 800x480`、`pitch: 3200`，与线性主平面 `Esmart0`（`XR24`，zpos 0）叠加正确；`KERNEL_AFBC_STATE/SRC/PITCH` 全 pass。
- **G2 CLUSTER_ONLY pass**：原子提交（`MODE_ID`/`ACTIVE`/connector/plane，不带主平面）成功；summary 中 `Video Port1` 下只有 `Cluster0-win0: ACTIVE`、`AB24[AFBC]`、`zpos: 0`，没有 Smart0/Esmart0 行，`KERNEL_*` 仍全 pass。结论：全屏只有一层 AFBC 时不需要退回 GPU 合成，D1 里为 G2 预留的降级分支实测不触发。
- **平台事实**：RK3566 只注册 3 个平面（Smart0/Esmart0 primary + Cluster0 overlay，其余为 mirror 窗口）；本板 DSI 挂在 VP1，停止 SF/HWC 后 encoder 解绑，必须按 `possible_crtcs` 选 CRTC，否则 `SetCrtc` 返回 EINVAL。
- **像素级验证的边界**：VOP2 没有 writeback，日志无法证明解码像素；该风险由"上游 RK356x + Panfrost + VOP2 AFBC 已实测"与后续真实界面回归共同兜底。
- **A1 上机（2026-12-08）**：应用窗缓冲实测 usage 为 `0x25`（`SCANOUT|RENDERING|TEXTURE`），
  采集类请求为 `0x224`（带 `SW_READ_OFTEN`，保持线性）；logcat 出现
  `afbc: 800x480 format=34324241` 等分配记录，`vop2/summary` 中
  `Cluster0-win0: ACTIVE`、`AB24[AFBC]`、`zpos: 0`、无主平面行，真实 UI 已经在
  cluster-only 模式下走 AFBC 扫描，`dmesg` 无 IOMMU/VOP2 异常。设备截图（GPU 采样
  AFBC 后合成）内容正常，说明压缩存储与 GPU 解码这一半无问题；剩余为 VOP2 解码的
  像素级确认（需目视/采集卡）以及录屏、多窗口、开关回退回归。
  录屏同样正常。验证边界（按用户决定）：回退开关、双屏、内核 4px 补丁不再单独验证，
  区域采样未单测（usage 0x224 已确认走线性），性能数据未采集。`width % 4 == 0`
  的 gralloc 准入已实现，但尚未进入当前已刷镜像，待下一次 vendorimage 生效。

## 视频 AFBC（解码 / 编码）与 RGA 调研结论

### 解码：VDPU346 硬件支持 AFBC_V2，主线需要移植

- MPP 的 SoC 能力表：`rk3566/rk3568 → vdpu34x`，`cap_fbc = SOC_CAP_AFBC_V2`，
  `cap_data_layout = RASTER | AFBC16X16`。硬件支持，不是猜测。
- 主线 rkvdec 的 VDPU381/346 补丁系列明确写着 "AFBC (not implemented here)"；
  我们的 `rkvdec-vdpu381-regs.h` 已有 `fbc_e`、`fbc_output_wr_disable`、
  `fbc_force_uncompress` 位，但缺捕获格式、`reg020` payload-offset 联合体与编程。
- MPP 的寄存器配方（`hal_h264d_vdpu34x.c`）：

  ```c
  fbc_hdr_stride = ALIGN(width, 64);                 // 特殊兼容：ALIGN(width,256)|256
  fbd_offset     = ALIGN(fbc_hdr_stride * (ver_stride + 16) / 16, SZ_4K);
  reg012.fbc_e = 1;
  reg018.y_hor_virstride  = fbc_hdr_stride / 16;
  reg019.uv_hor_virstride = fbc_hdr_stride / 16;
  reg020_fbc_payload_off.payload_st_offset = fbd_offset >> 4;
  ```

- 移植内容：新增 YU08/YU10 捕获格式（V4L2 需要新 fourcc 或厂商扩展）、按上式
  配置寄存器与缓冲大小、上报 `offset_y`（H.264/HEVC 4 行、VP9 0），并保留
  NV12/NV15 线性输出作为回退。

### 解码 AFBC 的缓冲布局（已落地到内核补丁）

- header stride `ALIGN(width,64)`，payload 偏移按 `ALIGN(hdr*(ALIGN(h,16)+extra)/16, 4K)`，
  H.264 `extra=16`、HEVC `extra=64`；
- body 每 16x16 超级块 `ALIGN(bpp*256/8,128)`，10bit 用 `bpp=15`（即 512B/块，
  不是 480B）；
- colmv 继续附加在 body 之后，`sizeimage = payload + body + colmv`；
- 每个超级块的 payload 偏移写在 header 里，**消费端不能自行假设 body 起点**；
- 可见图像从第 4 行开始（MPP `offset_y=4`），显示/合成要按 4 行补偿；
- CAPTURE 枚举顺序保持 NV12/NV15 在前，AFBC 仅在用户态显式选择时启用，
  既有播放路径不变。

### 编码：VEPU540 硬件支持 AFBC 输入，同样需要移植

- MPP 能力表：RK3566 的编码器是 `vepu540`（RKVENC），`cap_fbc = AFBC_V1 | AFBC_V2`，
  `cap_data_layout = RASTER | AFBC16X16`。
- MPP 的 vepu541 HAL 已实现：`afbcd_en` 由 `MPP_FRAME_FMT_IS_FBC()` 置位，
  `y_stride = fbc_hdr_stride`、`off_in[0] = fbc_offset`，并设置 `afbc_bsize`。
- 适用范围：**AFBC 压缩的 YUV420**（转码/已压缩源），RGBA 输入不走 AFBC；
  屏幕录制仍是 RGBA→YUV CSC 路径。主线 rkvenc 目前只有 NV12/NV12M/ABGR32，
  需要移植 AFBC 输入并回退线性。

#### 编码 AFBC 输入的具体配方（RK3568 TRM 1.1 §10.5）

- `VEPU_SRC_PROC`（0x058）**bit30** = `afbcd_en`；`txa_en` 仍是 bit29。
  （MPP `vepu541_reg.h` 的位域与此一致。）
- `VEPU_SRC_STRID`（0x114）：AFBC 时 `src_strd0` 是 **header stride**，
  16B 对齐；解码器/gralloc 的布局是 `ALIGN(width,64)`。
- `VEPU_ADR_SRC0` = header 基址；`VEPU_ADR_SRC1` 按版本区分：
  - **V2（解码器）**：也是 header 基址。V2 header 内部已经带 body 偏移，
    再叠加 `payload_offset` 会让每个 16x16 块读到错误数据；实测表现为整屏
    块状噪声；
  - **V1（ISP/相机）**：`header + payload_offset`，V1 header 不带 body 偏移。
- V1 header stride 用 `ALIGN(width,16)`，payload 偏移
  `ALIGN(hdr_stride * ALIGN(height,16) / 16, 4K)`，没有 colmv；
  V2 仍用 `ALIGN(width,64)`、`+64` 行与 colmv。
- `VEPU_DTRNS_MAP`（0x03c）bit27 = `afbc_bsize`，MPP 固定置 1（64B burst）。
- VEPU540 只支持 8bit 源（MPP 把 `YUV420SP_10BIT` 映射为 `VEPU5xx_FMT_BUTT`），
  所以编码 AFBC 输入只开放 `YU08`（V2）与 `YV08`（V1）；10bit 解码结果仍需
  线性 NV15/YV12。
- 4:2:2 暂不开放：HEVC/H.264 的 SPS 仍固定 `chroma_format_idc=4:2:0`，
  MPP 也只声明 420；需要先补 SPS/bitstream 再评估。

主线 rkvenc 已按上述配方实现：`kernel/rkvenc-v1/0009-rkvenc-afbc-input.patch`
新增 `YU08`（V2）与 `YV08`（V1）单平面格式、header stride/payload 计算与
寄存器位（V1 路径待 ISP/相机或合成 V1 缓冲上机验证）；设备侧用
`afbc_encode_test` 把解码器的 YU08 dma-buf 直接作为 `V4L2_MEMORY_DMABUF`
输入编码，1080p HEVC 8bit 单帧已通过（输出可解码、画面与源一致，
PSNR≈30dB 为编码损失）。

v4l2_codec2 侧也已补上 AFBC 输入（`v4l2_codec2/0005`）：

- `getVideoFrameLayout()` 先读 gralloc 元数据的 HAL 格式，`0x160` 判为
  AFBC_V2 YU08、`0x162` 判为 AFBC_V1 YV08（约定给相机/ISP），`0x161`
  （10bit）明确拒绝；
- `InputFrame` 带 `afbc` 标志，首帧不创建 FormatConverter；
- `V4L2Encoder::encode()` 在首帧重协商输入格式为 `YU08`，并把
  `v4L2FormatToVideoFrameLayout()` / `allocatedSizeFromV4L2Format()`
  对 AFBC 特判（使用 S_FMT 的 header stride/sizeimage，不按线性 bpp 反推）；
- 该路径尚未上机验证；验证用 `afbc_transcode_test`（MediaCodec 解码
  surface 直接给编码器），logcat 里应看到 `Input frame format: NV12 (AFBC)`
  和 `YU08` 输入格式。

### RGA：RK3566 的 RGA2 不支持 AFBC

官方 RGA 能力表（Rockchip_Developer_Guide_RGA）：AFBC 只出现在
**RGA2-Pro（RK3576，afbc32x8 input / rkfbc64x4 input）** 与
**RGA3（RK3588，afbc16x16）**；RK3566/RK3568 的 RGA2-Enhance 功能列里没有 AFBC，
主线和 BSP 的 RGA 驱动也没有 AFBC 代码。结论：

- RGA MUST 显式拒绝 AFBC 输入，不能把压缩数据当线性处理；
- 视频缩放/叠加优先交给 VOP2 Cluster 平面（支持 AFBC 缩放 4×）或 GPU（Panfrost
  支持 YU08/YU10 AFBC 采样）；只有必须用 RGA 的转换才先解压，并记录额外开销。

### 用户态布局（YU08/YU10）

- modifier：`AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 | AFBC_FORMAT_MOD_SPARSE`，
  **不带 YTR**（YTR 仅 RGB），VOP2 支持的 SPLIT 组合都要求 YTR，因此 SPLIT 不可用；
- header stride：`ALIGN(width, 64)`；payload 偏移按上式 4K 对齐；
- 总大小 = payload 偏移 + body（8bit 为 `w*h*3/2`，10bit 按位深换算），
  与 MPP 的 `vdpu_afbc_align_calc()` 一致；
- minigbm 需要独立的 YU08/YU10 布局实现（不能复用 4bpp RGB 的
  `afbc_bo_from_format()`），cros_gralloc 需要对应 HAL 格式映射。

### 相机/ISP AFBC_V1、4:2:2 与编码 RGB AFBC 的结论

- **硬件**：RK3566/68 的 ISP 是 v2.1；MPP 文档把 `AFBC_V1` 定义为 ISP 输出格式，
  payload 偏移默认按 `ALIGN(ALIGN(w,16)*ALIGN(h,16)/16, 4096)` 计算，header stride
  按 16 字节对齐；具体平面布局由 ISP 驱动声明。
- **主线现状（关键依赖）**：`rkcif`/VICAP 已进主线，但 RK3566/68 的 ISP v2.1 主线驱动
  仍是 WIP（FOSDEM 2026 状态矩阵：ISP MIPI RX、main/self path、3A 均为 WIP/paused）；
  新的 `rkisp2` 首版只支持 RK3588。也就是说，相机 AFBC_V1 能否落地取决于我们自己
  把 ISP v2.1 驱动和 AFBC 输出做出来；在此之前相机链路只能回退线性 YUV。
- **4:2:2**：VOP2 的 `formats_cluster[]` 含 YUYV/Y210，`vop2_convert_afbc_format()`
  映射到 `VOP2_AFBC_FMT_YUV422/YUV422_10BIT`，`vop2_afbc_uv_swap()` 对它们返回 true；
  Mesa 侧 `pan_afbc_format()` 有 YUV422_1C8/2C8/4C8/4C10 等模式，`panfrost_lower_yuv_format()`
  也覆盖 YUYV/Y210，因此 GPU 采样与显示扫描都有基础。生产者是 ISP（或未来的 4:2:2 解码），
  modifier 仍用 `16x16|SPARSE`（不带 YTR）。
- **编码端 AFBC 输入**：MPP 的 vepu541/540 支持 YUV420/YUV422/RGB + FBC，但 FBC 是
  Rockchip 私有 AFBC_V2。VEPU541 对 RGB AFBC 仅支持该私有规格，本项目 GPU
  （Panfrost/Mesa）只输出标准 ARM AFBC，无法生成 V2，实测 `RKVENC encode timed out`，
  已明确拒绝；相机 YUV AFBC 仍可作为候选（生产者是 ISP/解码器）。
- **显示消费**：AFBC_V1/V2 的 YUV420/422 都由 Cluster0 解码；4:2:2 的 U/V 顺序依赖
  `uv_swap`，必须用探针核对（YUYV/Y210 与 YU08 的 swap 不同）。

### 实测：1080p HEVC Main10 解码 AFBC 单帧直出（2026-12-09）

- `afbc_yuv_decode_scanout_test hevc 1080p-main10 yu10`：
  驱动接受 `YU10`（未回退 NV15），分配 `pitch=3600`、`size=5361664`
  （139264 payload + 4177920 body + 1044480 colmv），`AddFB` 与
  `SetPlane` 成功，Cluster0 直出画面正常；
- 关键坑：**DRM pitch 不是 AFBC header stride**。VOP2 用
  `pitches*8/bpp` 反推源宽（YU08 bpp=12、YU10 bpp=15），所以 minigbm 必须
  写 `width*bpp/8`（1920 10bit → 3600）；写 header stride（1920）会让 VOP2
  算出 1024 的源宽，画面全乱；
- 源矩形按 MPP `offset_y=4` 裁顶部 4 行后画面正常，证明该偏移需要消费端补偿；
- 追加验证（同日）：720p H.264 YU08（pitch 1920）、4K HEVC Main10 YU10
  （pitch 7200）、4K H.264 YU08（pitch 5760）均能解码并直出；
- 待验：`vop2/summary [AFBC]`（debugfs 需先挂载）、真实播放器（C2 direct AFBC）。

### 一个待定的边界：AFBC 的 4 行垂直偏移

- 1080p（coded 1088 / display 1080）用 `src_y=4` 画面正确；
- 但 4K HEVC 的 coded 高度就是 2160，`4+2160` 越界，探针按 `coded-src_y`
  截成 2156 行；720p 同理被截成 716 行。两者肉眼看不出，但不是严格正确；
- 结论：C2 接入时不能无脑用 4，应按 `(coded_h - display_h)/2` 推导
  （1088→4、720/2160→0），并用 C2 crop 传递；探针已按该规则修正。
- `vop2/summary` 已确认：Cluster0 `YU08/YU10 [AFBC]`、pitch 分别为
  1920/3600/7200/5760（与 `width*bpp/8` 一致）、`src pos[0,4]`。

### 实测：真实播放器接入 AFBC 遇到"单 AFBC 平面 + GPU 不能采样 YUV AFBC"

- C2 侧已切到 AFBC：`fmt=0x160`、block `1920x1088`、每帧直接交付 Surface 块；
- 但 `vop2/summary` 里 Cluster0 是 UI 的 `AB24 [AFBC]`，视频层不在任何 VOP2
  平面上——说明视频被 GPU 合成；
- Mesa 的 `pan_afbc_format()` 只列了 RGB（无 YUV420_8BIT/10BIT 的 AFBC 模式），
  所以 Panfrost 无法采样 YUV AFBC，合成结果就是黑屏；
- 结论：**视频 AFBC 与 UI AFBC 不能同时存在**。第一次尝试只让 client target
  线性化，但 Cluster 仍被 app 窗口（A1，usage 0x25）占用——UI 层本身也是
  AFBC；因此开启视频 AFBC 时必须让**所有 RGB 层**退化为线性；
- 第二个坑在 HWC 的平面匹配顺序：`LayerToPlaneJoiningPlan` 按层序取平面，
  主平面不支持 AFBC 时被永久丢弃，底层视频占 Cluster 后，线性 client target
  无平面可用 → `return {}` → 全 GPU 合成 → 黑屏。表现为"只闪现一帧视频，
  随后被 UI 盖住"。已用补丁 `drm_hwcomposer/0003` 改成两遍匹配（先
  overlay-required 层，再其余层）；
- 剩余限制：只有两个可用平面，3 层以上仍会整体回退；需要 tasks 10 的
  仲裁/部分 client 合成策略。

### 黑屏的真实根因：gralloc4 PlaneLayouts 缺 YU08/YU10

现象：C2 已输出 AFBC（fmt=0x160、block 1920x1088），但播放时面板一帧后黑；
scrcpy（另一条 GPU 合成路径）正常；HWC 日志反复出现：

```text
Bad handle metadata
Failed to get fds (err=-22)
No plane left for layer 1 (format=AB24 ...)
```

链条：

1. `CrosGralloc4Utils.cc` 的 `PlaneLayouts` 表没有 `YUV420_8BIT/10BIT`；
2. `getPlaneLayouts()` 返回 `EINVAL`，但 `CrosGralloc4Mapper` 没检查返回值；
3. gralloc4 返回**空布局**，`BufferInfoMapperMetadata::GetFds()` 看到
   `sizes[0] == 0` → `Bad handle metadata`；
4. HWC 判定 `fb == nullptr`，视频层 `IsLayerUsableAsDevice()` 为假 → 全部
   client 合成；
5. 同一份缺失元数据也让 GPU/合成路径拿不到正确的 stride/size → 黑屏。

AB24/NV12/NV15 都在表里有登记，所以只有 YUV AFBC 视频层坏。

修复：补表 + 让 `getPlaneLayouts()` 失败时显式返回 `BAD_VALUE`（minigbm
补丁 `0006`）。修复后实测：

- 8bit（H.264/HEVC）：`Cluster0 YU08[AFBC]`、`src pos[0,4]`、`zpos 0`，
  主平面线性 client target；
- 10bit（HEVC Main10）：`Cluster0 YU10[AFBC]`、pitch 3600、`zpos 0`，
  画面正常；
- 回退（`debug.rkvdec.c2.afbc=0`）：播放正常，走原 NV15/YV12 路径。

### 实测：视频 AFBC 开/关对比（1080p HEVC Main10，30fps 源）

| 模式 | 视频平面 | UI 平面 | fps（3 组） | submit | latency avg/max |
| --- | --- | --- | --- | --- | --- |
| AFBC 开 | Cluster0 `YU10[AFBC]` zpos0 | Esmart0 `AB24` 线性 zpos1 | 30.2 / 36.0 / 30.3 | 27.5–31.8ms | 28.7–33.4 / 35–40ms |
| AFBC 关 | Esmart0 `NV15` 线性 zpos0 | Cluster0 `AB24[AFBC]` zpos1 | 36.4 / 29.7 / 29.8 / 30.7 | 27.4–32.2ms | 28.2–34.2 / 39–55ms |

4K HEVC Main10 追加对比（同源 30s）：

| 源 | 模式 | 视频平面 | fps | submit | pump | latency avg/max |
| --- | --- | --- | --- | --- | --- | --- |
| 4K30 | AFBC 开 | Cluster0 `YU10[AFBC]` | 29.8–30.2 | 29.2–29.8ms | 0.22–0.37ms | 33.4–34.0 / 37.6–38.4ms |
| 4K30 | AFBC 关 | Esmart0 `NV15` | 29.7–30.3 | 30.0–30.9ms | 0.37–0.67ms | 33.9–34.5 / 37.6–38.9ms |
| 4K60 | AFBC 开 | Cluster0 `YU10[AFBC]` | **59.9–60.2** | 13.2–13.3ms | **2.39–2.45ms** | **16.9–17.0 / 19.1–20.7ms** |
| 4K60 | AFBC 关 | Esmart0 `NV15` | 47.8–48.2 | 12.9–13.2ms | 6.7–6.9ms | 21.0–21.2 / 23.8ms |

结论：

- 4K30 被源帧率限制，两者都是 30fps，差异在噪声内；
- **4K60 是分水岭**：AFBC 开能稳定 60fps，关只有 ~48fps（+25%），
  `pump` 从 ~6.8ms 降到 ~2.4ms，端到端时延 21ms → 17ms；
- 1080p60 两边都能 60fps（submit ~15.8ms），说明 1080p 不是瓶颈；
- 以上数据是在 `debug.rkvdec.c2.afbc_ui_linear=1`（视频 AFBC + UI 线性）
  形态下测得；新默认允许 UI/video AFBC 共存（`afbc_ui_linear=0`），
  共存形态需要复测；
- 要单列视频带宽收益需要 DMC/总线计数器（本板 devfreq 只有 gpu 与
  video-codec，且无 `load` 属性），后续用 `cur_freq`/功耗计替代；
- 1080p AFBC 开时 `screencap`/`screenrecord` 已成功（shot.png/rec.mp4 生成）。

默认值与开关（产品形态）：

- `debug.rkvdec.c2.afbc` 默认 **1**（视频 AFBC 开启）；
- `debug.rkvdec.c2.afbc_ui_linear` 默认 **1**（视频优先、UI 线性）。单 AFBC
  平面下 UI 与视频无法同时 AFBC；设为 0 仅供纯 UI/实验，视频出现后仍会让
  视频独占 Cluster（见下方 2026-12-10 实测）。

### 实测：单 AFBC 平面下视频 + UI 的共存形态（2026-12-09）

用 `dumpsys SurfaceFlinger` + `vop2/summary` 对比两种属性：

| `afbc_ui_linear` | HWC 层 | Cluster0 | Esmart0 | 结果 |
| --- | --- | --- | --- | --- |
| 0 | 全部 CLIENT | `AB24[AFBC]`（client target） | 无 | 视频被 GPU 合成进 AFBC target，失去 AFBC 扫描 |
| 1 | 视频 device / 其余 client | `YU08[AFBC]`（视频） | `AB24` 线性 client target | 视频 AFBC 直出，UI 线性 |

结论：RK3566 只有一个 AFBC 平面，**视频 AFBC 与 AFBC client target 不能同时上屏**。
因此默认策略调整为：

- app 窗口（`SCANOUT|RENDERING|TEXTURE`，A1）仍自动 AFBC；
- SF client target（`RENDERING|TEXTURE`，无 SCANOUT，A2）**默认线性**，
  用 `debug.minigbm.afbc.client_target=1` 显式开启；
- `debug.rkvdec.c2.afbc_ui_linear=1` 保留为全局回退（所有 RGB 线性）。

HWC 侧对应改成“能力优先 + RGB 源带宽分数”仲裁（`drm_hwcomposer/0004`）：
YUV AFBC 必须 device；没有 YUV 时 RGB AFBC 按 `src_w*src_h*bpp` 选最大。

**上机状态与 A2 判别修复（2026-12-09 ~ 2026-12-10）**：

- `afbc_ui_linear=1`：稳定得到 `Cluster0 YU08/YU10[AFBC]` + `Esmart0 AB24`
  线性，HWC 日志无 `rejected`；
- `afbc_ui_linear=0`（2026-12-10 复测）：视频播放时 dmesg 证实
  `Cluster0-win0[1920x1080->800x450] fmt[YU08 AFBC]` +
  `Esmart0-win0 fmt[AB24 线性]`，**视频 AFBC 仍然直出**；只有在视频未起或
  纯 UI 的瞬间，AB24 AFBC 会因单平面报
  `No plane left for layer 0 ... falling back to client` 并回退，视频出现后
  恢复。原先“`=0` 时全部 CLIENT、视频被合成”的结论需要修正：那主要是
  client target 仍为 AFBC 时的旧行为；
- 2026-12-10 抓到 client target 的真实分配日志：
  `afbc: 800x480 fmt=34324241 use_flags=0x25`，确认它**带 SCANOUT**。
  `0x25` 来自 `FramebufferSurface` 的 consumer usage
  `HW_FB|HW_RENDER|HW_COMPOSER`（`HW_COMPOSER` 映射为 `SCANOUT|TEXTURE`），
  BufferQueue 分配时把 consumer 位 OR 进 producer usage；原判据
  “无 SCANOUT 即 client target”永远不成立，所以 A2 线性没有生效；
- 修复（minigbm `0006` 更新）：`cros_gralloc` 把 `GRALLOC_USAGE_HW_FB`
  映射为独立的 `BO_USE_CLIENT_TARGET`，`drv_get_combination()` 在组合匹配
  时忽略该提示位，rockchip 后端据此让 client target 默认线性；
  `debug.minigbm.afbc.client_target=1` 仍可恢复 A2 AFBC；
- A2 线性修复已上机确认：`Esmart0` 为 `AB24` 线性，视频 `YU08[AFBC]` 上
  `Cluster0`。

**结论（默认形态）**：生产默认固定 `afbc_ui_linear=1`。单 Cluster 平面下
“视频 AFBC + UI AFBC”物理上不可行（YUV AFBC 不能被 GPU 采样），视频必须
独占 Cluster、UI 走线性客户端合成；UI-only 场景的 AFBC 收益在当前 HWC
joiner 下也无法上屏（`No plane left` 后回退），属于已知限制。

默认固定为 `afbc_ui_linear=1`（产品属性已设置）；`=0` 不再是推荐形态，
仅用于纯 UI/实验，视频出现后 HWC 仍会让视频独占 Cluster。

### 播放冻结：C2 pending work 的 timestamp 冲突（2026-12-09）

现象：播放一段时间后画面冻结、音频继续；拖动进度条可恢复一阵。AFBC 与
线性输入都会出现，说明与 AFBC 布局无关。

`logcat -s RkvdecC2Decoder` 在冻结前出现：

```text
duplicate pending timestamp 409509511
```

根因：`RkvdecC2Decoder` 用 `std::map<uint64_t, PendingWork>` 记录待完成的
work，key 是 timestamp。播放器/容器出现重复 PTS 时，后一个 work 会覆盖
前一个；被覆盖的 work 永远等不到输出，CCodec 输出队列停住，于是画面冻结，
音频（独立管线）继续。`onFlush`/seek 清空 `mPending` 后恢复。

修复：`mPending` 改为 `std::multimap`，重复 timestamp 不再覆盖，按插入
顺序保留；输出时 `find()` 取最早登记的一个，EOS 只删除自己那一个。
改动在 `RkvdecC2Decoder.h/.cpp`；用户已完成长时间播放回归，确认不再冻结
（2026-12-10）。

### 实测：AFBC 零拷贝转码（2026-12-10）

解码器把 AFBC 结果直接渲染到 v4l2 编码器的 input surface，整条链路不经过
CPU。1080p HEVC 8bit、150 帧素材的实测：

| 输入 | 耗时 | 结果 |
| --- | --- | --- |
| AFBC `YU08`（HAL 0x160） | 1.51s | `enc=151`，输出 1920x1080 HEVC 150 帧 |
| 线性 `NV12` | 1.67s | `enc=151`，输出 1920x1080 HEVC 150 帧 |

日志证据：`afbc direct frame ... fourcc=0x38305559`、
`afbc yuv: 1920x1088`、`Input frame format: NV12 (AFBC)`、`YU08`。
输出 `out.h265` 用 `ffprobe` 确认帧数与源一致。

这条路径连续暴露了三个与 AFBC 无关的坑，均已在补丁/探针中修复：

1. **探针是纯 native 进程，没有 binder 线程池**：AIDL Codec2 的 bufferpool2
   通过 binder 回调归还 buffer，线程池没起来就收不到回调，解码器吃 3 个
   输入 buffer 后停住（`fed=3 dec=0`）。修复：探针启动时调用
   `ABinderProcess_setThreadPoolMaxThreadCount()` + `ABinderProcess_startThreadPool()`，
   链接 `libbinder_ndk`。Java 播放器由 framework 自动启动线程池，故一直正常。
2. **默认输入格式 ARGB 让 surface 输入走 CPU 转换**：补丁 `v4l2_codec2/0001`
   把 `kInputPixelFormat` 改为 ARGB；surface 输入是 NV12 时
   `inputFormat() != format`，`EncodeComponent` 去建 `FormatConverter`，而它
   创建失败 → `reportError(C2_CORRUPTED)` → 组件停摆。修复：
   `v4l2_codec2/0006` 对 graphic 输入不再建 converter，首帧按实际格式重协商
   V4L2 输入（复用 `0005` 的 `reconfigureInputFormat()`）。
3. **minigbm 不给编码器用途分配 AFBC**：`0006` 的 YU08/YU10 组合只有
   `HW_VIDEO_DECODER|SCANOUT|TEXTURE`；而 Android gralloc 给所有
   `HW_VIDEO_ENCODER` 附带 `SW_READ`，组合校验失败。修复：`minigbm/0007`
   补 `HW_VIDEO_ENCODER + SW_READ`，后端对编码器用途放行 `SW_READ`（AFBC
   只交给硬件编码器，不会真正 CPU 读）。

结论：AFBC 解码→编码零拷贝与线性回退两条路径都已上机通过，D10 中
“编码 AFBC 输入在主线未验证”的风险关闭（YUV420 8bit V2 部分）。

## Risks / Trade-offs

- [VOP2 的 body 偏移规则与 Mesa 不一致（G1 失败）] → 探针定位后改 minigbm 常量；若规则要求 1024 而 Mesa 用 128，则需要评估 Mesa 侧补丁，届时暂停并回到设计。
- [AFBC 层成为唯一显示层时 Cluster-only 不出图] → 2026-12-08 实测已通过（VP1 + 仅 Cluster0），该风险关闭；若未来换平台出现同类问题，回退 GPU 合成。
- [颜色 R/B 互换] → 探针用四象限红/绿/蓝/白图案；已现场确认 RGB AFBC 显示正常，该风险关闭。
- [4px 未对齐被静默裁剪] → HWC 准入 +（可选）内核补丁；验收包含非对齐用例。
- [HWC modifier 校验引入回归，导致全 CLIENT] → 无 `IN_FORMATS` 时保持旧逻辑；回归用 `dumpsys SurfaceFlinger` 的合成类型与 HWC 日志核对，必要时用开关整体关闭 AFBC 验证基线。
- [AFBC 缓冲被 CPU 误用导致映射失败] → 准入条件排除全部 SW 位；截图/采样回归用例覆盖。
- [客户合成目标为 AFBC 时与上层线性层的叠加/主序出错] → Cluster0 在最底层（zpos 0）、
  线性层由主平面输出；探针已实测 cluster-only 与"AFBC + 线性"两种组合，验收再覆盖
  一次真实 UI 的 client composite 场景。
- [双屏并发时 AFBC 平面归属错误] → 本板只有 DSI 输出，双屏测试不适用；保留为换板时的复查项。
- [唯一的 AFBC 平面被占满] → RK3566 只有一个 AFBC 平面（Cluster0）；多个 AFBC 层时
  只有最底层能直接扫描，其余由 GPU 合成进客户目标，行为正确、收益受限。
- [解码 AFBC 的 payload 偏移/header stride 与 VOP2 解码器理解不一致] → 扩展探针
  `--yu08`：把解码 dmabuf 同时做 GPU 采样与 Cluster 扫描对照；不一致时按实测值调整
  minigbm 布局或回退线性。
- [H.264/HEVC 的 4 行垂直偏移未补偿] → 驱动上报 offset_y，HWC/合成按偏移取图；
  验收包含顶部灰线检查。
- [编码 AFBC 输入在主线未验证，寄存器行为与 MPP 有差异] → 先做单帧转码对比
  （AFBC 输入 vs 线性输入，码流可解且画面一致），失败即回退线性 NV12/NV12M。
- [单一 AFBC 平面仲裁策略不稳定] → 能力优先 + 源带宽分数：YUV AFBC 必须
  device，RGB AFBC 按源像素×bpp 选最大；多 YUV 冲突只警告不强行合成；验收
  覆盖视频+UI 双 AFBC 与 AFBC+线性两种组合。
- [RGA 静默处理 AFBC 产生错误图像] → 驱动/中间层显式拒绝并打日志，上层回退
  VOP2/GPU；验收包含 RGA 拒绝用例。
- [RK3566 ISP v2.1 主线驱动未就绪，AFBC_V1 无法产出] → 相机链路先回退线性 YUV；
  ISP 驱动与 AFBC_V1 输出作为相机 bring-up 的前置条件单独立项跟踪。
- [AFBC_V1 的 payload/header 布局与 AFBC_V2 不同] → 消费者必须使用 ISP 驱动报告的
  stride/offset，探针增加 AFBC_V1 用例，不假设与解码器布局相同。
- [4:2:2 的 U/V 顺序或 YTR 使用错误] → 探针 `--yu08` 扩展 YUYV/Y210 用例，核对
  uv_swap 与颜色；错误时按实测修正或回退线性 NV16/YUYV。
- [RGB AFBC 编码输入] → VEPU541 对 RGB AFBC 仅支持私有 V2，Panfrost/Mesa 只输出
  标准 ARM AFBC，无法生成 V2；实测 `RKVENC encode timed out`，驱动拒绝 `AB08`，
  回退线性 RGBA。风险关闭。
- [非 8888 RGB AFBC 与 VOP2 解码不一致] → 已实测：565 花屏、888/AB30 上下颠倒、
  XB30 FBO 不完整；8888 同族正常。VOP2 与 minigbm 都“放行”这些格式，差异落在
  Mesa 的 AFBC 编码与 VOP2 非 8888 解码的 subblock/YTR/half-block 组合。按
  Non-Goals 不改 Mesa，**决定永久限制在 8888 族**，非 8888 仅保留
  `--modifier` 显式实验，不自动准入。
- [性能收益不如预期（尤其 800×480 内屏）] → 立项口径限定为"减少 GPU 合成读写与启用 Cluster 平面"，验收记录实测数据，不为未达标而扩大范围。

## Migration Plan

1. 探针（Phase C）：合入 `afbc_scanout_test`，由用户编译刷机执行，记录 G0–G3 结论。
2. gralloc 补丁（A1）：按探针结论落地 AFBC 准入，默认开启；保留 `nocompression` 回退。
3. HWC 补丁（A1）：`IN_FORMATS` 解析 + modifier 校验 + 4px 准入。
4. 回归：单屏、全屏/多窗口、截图与录屏。
5. A2（同一变更内）：把 gralloc 准入放宽到客户合成目标（0x24），重刷后确认
   client composite 场景下底层为 AFBC、上层线性层叠加正常，并复跑截图/录屏。
6. 解码 AFBC（VDPU346）：rkvdec 增加 YU08/YU10 捕获与 AFBC_V2 寄存器配置，
   minigbm/cros_gralloc/C2 协商；先用探针 `--yu08` 验证 GPU 采样，再验证 Cluster 扫描。
7. 编码 AFBC（VEPU540）：rkvenc 增加 AFBC YUV420 输入，v4l2_codec2 协商；验证
   解码→编码转码零拷贝，失败回退线性。
8. RGA 策略：RGA2 对 AFBC 输入显式拒绝并回退 VOP2/GPU，补日志与验收用例。
9. 联合回归：解码→显示、解码→编码、UI AFBC、视频 AFBC+UI 混合、截图/录屏、性能。
10. 相机 AFBC_V1（依赖 ISP）：随 ISP v2.1 驱动 bring-up 实现，验证相机→显示、
    相机→编码；驱动未就绪期间回退线性并记录限制。
11. 4:2:2 与编码 RGB（本变更待验证，不依赖相机）：扩展 minigbm/probe 的 YUYV/Y210
    用例与 RGBA AFBC 编码输入，不支持则回退。

回退：任一阶段异常，`MINIGBM_DEBUG=nocompression` 或回退对应补丁即可恢复全线性行为，无数据迁移。

## Open Questions

- G1（布局）与 G2（含 cluster-only）均已由 2026-12-08 实测确认通过；G2 的降级预案不再触发，保留为文档记录。
- **A2 上机（2026-12-08）**：`afbc_scanout_test --policy` 六项全 pass（0x25/0x24 → AFBC，
  0x224/linear/非 4 对齐/超宽 → 线性），gralloc 准入矩阵闭合；真实 UI 的 summary 仍为
  单层 `Cluster0 [AFBC]`（全 GPU 合成合为一层），截图/录屏正常，投屏播放视频的格式与
  帧率正常。现场查看 DSI 面板：界面与视频显示正常，RGB AFBC 的 VOP2 解码像素确认。
  - 发现并修正一处日志误报：宽 2600 时后端会回退线性，但成功分支仍打印 `afbc:`；
    现按 `bo->meta.format_modifier` 区分 `afbc:` / `afbc fallback:`，并打印 `use_flags`。
- 像素级确认口径：投屏/采集卡验证的是 GPU 合成路径；本次已直接观察 DSI 面板并确认
  显示正常，RGB AFBC 的 VOP2 解码风险关闭。视频/相机 AFBC 的像素验证要等对应路径
  实现后再做。
- AFBC 是否对 1080p60 的持续显示有明显功耗收益，待 A2 稳定后补测；不改变本期实现范围。
- 视频 AFBC（YU08/YU10 解码输出、YUV420 AFBC 编码输入）已实现并上机验证，
  由 tasks 7–11 覆盖；编码 V1（YV08）仍待相机/ISP 或合成 V1 缓冲验证。
- RGA2 的 AFBC 拒绝策略需要在驱动或中间层落地；当前先按规范要求记录，待实现验证。
- 相机 AFBC_V1 依赖 ISP v2.1 主线驱动（当前 WIP）；若相机 bring-up 采用线性输出，
  本变更的相机 AFBC 要求只能部分交付，需在验收记录中明确。
- **Codec2 偶发 SIGSYS（2026-12-09）**：观看视频时偶发
  `init: Service 'vendor.media.c2-6xyun' ... received SIGSYS`，服务被杀后
  播放器报“无法播放此视频”。这是独立的 seccomp 缺 syscall 问题，需要抓
  `audit: type=1326 ... syscall=NN` 后补
  `android.hardware.media.c2-extended-seccomp_policy`；与播放冻结分开处理。
- **A2 client target 线性（已上机验证）**：client target 的
  `use_flags=0x25` 带 `SCANOUT`，原“无 SCANOUT”判据不成立；现改为
  `HW_FB → BO_USE_CLIENT_TARGET` 判别，默认线性、属性可恢复 A2 AFBC。
  已确认 `Esmart0` 为 `AB24` 线性、`Cluster0` 为 `YU08[AFBC]` 视频直出。
