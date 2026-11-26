# Design

## Context

见 `proposal.md` 的 Why。当前可核实的状态：

- 主线 hantro 驱动绑定 `rockchip,rk3568-vepu`（VEPU121，`0xfdee0000`），但 `rk3568_vepu_variant.codec` 只有 `HANTRO_JPEG_ENCODER`，编码格式表里没有任何 H.264 项；
- RK356x 设备树只有 `vpu`（解码）与 `vepu`（JPEG 编码）节点，`rkvenc` 只有 QoS 残留（`qos_rkvenc_*`），没有设备节点；
- 主线 `drivers/media/platform/rockchip/` 只有 `rga`、`rkisp1`、`rkvdec`，没有编码驱动；
- 板级内核为 6.18.33 mixed build，板级只加模块；fragment 位于 `common/arch/arm64/configs/orangepi3b_gki.fragment`，模块清单在 `common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS`；
- `RK3568_PD_RKVENC` 已在 `include/dt-bindings/power/rk3568-power.h` 与 `drivers/pmdomain/rockchip/pm-domains.c` 中定义，`ACLK_RKVENC`/`HCLK_RKVENC` 等门控也在 `clk-rk3568.c` 中；
- 树内 `external/v4l2_codec2` 是有状态 M2M 实现：输入 `V4L2_PIX_FMT_NV12M`/`NV12`，输出 `V4L2_PIX_FMT_H264`，使用 `BITRATE`、`GOP_SIZE`、`FORCE_KEY_FRAME` 等标准控件，没有 request API；
- 产品固定 `media.c2.hal.selection=aidl`，HIDL 服务不会被枚举；AOSP 的 AIDL service 模板明确要求厂商替换 `StoreImpl`。

约束：

- 不引入厂商 MPP/`mpp_service` 私有栈作为本变更的实现；
- 不修改 `media.c2.hal.selection`，不牺牲现有软件编解码器；
- 驱动以补丁序列随板级内核维护，不追求上游化；
- 所有能力必须有可回退路径。

## Goals / Non-Goals

**Goals:**

- 通过标准有状态 V4L2 接口交付 RK3566 的 H.264 与 HEVC 硬件编码；
- 应用可通过 MediaCodec 枚举并使用这两个编码器，硬件不可用时自动回退软件；
- 编码器能力声明与驱动实际能力一致；
- 编码器可单独禁用/卸载，不影响解码、显示与软件编解码器。

**Non-Goals:**

- 不实现 10bit、secure encode、ROI、B 帧；
- 不实现厂商 MPP 栈；
- 不修改 V4L2 stateless encoder uAPI；
- 不承诺 4K 编码，目标为 1080p60。

## Decisions

### D1：选择 RKVENC/VEPU540，不选 VEPU121

VEPU121 看似更省事（主线 hantro 已有 stateful JPEG 编码框架），但证据不支持：

- Bootlin 的 H.264 编码分支只实现 RK3399 的 H1，基线是 5.11-rc4，用户态走 request API + 私有 stateless 控制项，与树内 stateful 组件不兼容；
- 2022 年在 RK3568 上的一次实测产出的码流无法解码，但作者随后说明是移植破坏了 hantro 驱动，结论是「支持与否仍未可知」，此后没有成功报告；
- 厂商 MPP 在 RK356x 上的 H.264 编码走 VEPU540 的 HAL，VEPU121 在下游只被当作 JPEG 编码器。

因此把 VEPU121 视为「能力未证实」，不作为交付路径。

### D2：采用有状态 V4L2，不采用 stateless

- 树内 `external/v4l2_codec2` 已经是 stateful 实现，且格式与控件完全匹配；
- stateless encoder uAPI 截至 2026-11 仍是 RFC，明确定义还会变化；
- 2026-11 的 RKVENC v1 驱动本身就是 stateful，内核负责 SPS/PPS、参考帧与 CBR，用户态只做普通 M2M 编码。

### D3：驱动来源与回移策略

驱动取自 2026-11 的 RKVENC v1 系列（Daniel Golle），按 6.18 编写，OpenWrt 的 `patches-6.18` 已携带。回移时：

| 补丁 | 内容 | 处理 |
| --- | --- | --- |
| `183-01` | DT binding（`rockchip,rk3568-rkvenc` / `rv1126-rkvenc`） | 保留 |
| `183-02` | RV1126 的 PD/VEPU 时钟树 | 跳过（RK3566 时钟已存在） |
| `183-03` | stateful V4L2 编码驱动 | 保留 |
| `183-04` | RV1126 设备树节点 | 跳过 |
| `183-05` | 为 binding 增加 operating-points | 保留 |
| `183-06` | 频率调节支持 | 保留 |
| `183-07` | RV1126 OPP 节点 | 跳过 |
| `183-08` | RV1126 NPU 绑定 | 跳过 |

补丁序列固定版本并记录来源，不跟随上游漂移。

该系列只在 RV1126（vepu541）上验证过。RK3566 在 Rockchip MPP 里同样由 `hal_h264e_vepu541.c` 承载（其 HAL 注册表 `soc_type` 含 `RK3566/RK3567/RK3568`，而 `hal_h264e_vepu540c.c` 只覆盖 `RK3528/RK3562`），因此本驱动的 vepu541 寄存器布局与字段语义对 RK3566 成立；实测也确认按该布局可以正常出流。曾按 vepu540c/vepu510 的取值把 `SRC_FMT` bit7 置 1，实测编码直接超时，已回退，详见 `research.md` 5.8。

### D4：设备树与资源

在 `rk356x-base.dtsi` 增加：

- `rkvenc: video-codec@fdf40000`，`compatible = "rockchip,rk3568-rkvenc"`，三路时钟 `axi`/`ahb`/`core`、三路复位、`iommus = <&rkvenc_mmu>`、`power-domains = <&power RK3568_PD_RKVENC>`；
- `rkvenc_mmu: iommu@fdf40f00`，双 bank（`0xfdf40f00` 与 `0xfdf40f40`），使用主线 `rockchip,rk3568-iommu`。

板级 dts 打开 `status = "okay"`。默认保持 `disabled`，由板级显式开启，避免影响其他 RK356x 板。

频率调节依赖 OPP：SoC dtsi 提供 `rkvenc-opp-table`（297 MHz / 400 MHz）与 `#cooling-cells = <2>`，板级补 `venc-supply = <&vdd_logic>`；没有该供电的板子仍可用固定频率，驱动在缺少 `operating-points-v2` 时会跳过 devfreq。

### D5：不使用厂商 MPP 栈

| 维度 | RKVENC V4L2 | MPP |
| --- | --- | --- |
| 接口 | 标准 V4L2 | 私有 ioctl |
| 用户态 | 树内 `v4l2_codec2` | `libmpp` + 自写组件 |
| 许可证 | GPL 内核 | 编码器 Apache-2.0，Codec2 组件无 LICENSE |
| 安全面 | 主线风格 | 公开审计存在非特权可达的堆破坏 |
| 6.18 先例 | 驱动本身即 6.18 | 仅 RK3588 的 `rkvenc2` |

MPP 保留为回退方案：若本变更在 RK3566 上无法出流或画质不达标，另立变更转 MPP，不在本变更内混合两套栈。

### D6：Codec2 接入

```mermaid
flowchart TB
    S["scrcpy / 录屏"] --> MC["MediaCodec"]
    MC --> ST["C2 AIDL Store<br/>c2.v4l2.avc.encoder<br/>c2.v4l2.hevc.encoder"]
    ST --> VC["libv4l2_codec2<br/>本地补丁"]
    VC -->|"/dev/video*"| RK["rockchip-rkvenc.ko<br/>V4L2 M2M"]
    RK --> HW["VEPU541<br/>BGRA8888 + 硬件 CSC"]
    DT["rkvenc + rkvenc_mmu 节点"] -.-> RK
```

- 对 `external/v4l2_codec2` 的改动以补丁形式保存在
  `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/`，由 `apply-patches.sh`
  幂等应用；上游目录不提交本地修改，便于 fetch/rebase；
- 厂商服务 `android.hardware.media.c2-service-6xyun` 以 vendor 可执行文件安装，挂 `android.hardware.media.c2.IComponentStore/default`，注册 `c2.v4l2.avc.encoder` 与 `c2.v4l2.hevc.encoder`；
- `media_codecs_c2.xml` 声明这两个组件，不声明未实现的格式；
- 软件编解码器保持原样，`media.c2.hal.selection` 不变。

运行时沙箱：服务的 seccomp 基础策略（`android.hardware.media.c2-default-seccomp_policy`）面向纯 Binder 转发的 Codec2 服务，不含编码线程所需的系统调用。编码线程一旦启动，`V4L2Device::open()` 的 `eventfd`、libchrome 消息泵的 `timerfd_*` 与 `ALooper` 内部 `epoll_*` 都会被拒绝并触发 `SIGSYS`，服务被 init 反复重启。因此额外提供 `android.hardware.media.c2-extended-seccomp_policy`，由 `libavservices_minijail` 与基础策略拼接后统一加载（`frameworks/av/media/module/minijail/minijail.cpp`）。策略只补充这几类调用，其余仍受基础策略约束。

驱动侧补充：有状态 V4L2 编码客户端在 `S_FMT` 之后无条件用 `VIDIOC_S_SELECTION`（失败再退 `VIDIOC_S_CROP`）声明可见矩形，两者都缺失时编码器创建直接失败。驱动补 `g_selection`/`s_selection`，但硬件按协商尺寸出流、没有编码前裁剪级，因此只接受与协商尺寸一致的矩形，更小的矩形明确报错，避免码流尺寸与声明不一致。

输入行跨度：实测 gralloc 给出的跨度与 `ALIGN(width, 16)` 相同，驱动保留上游写法；RGB 输入例外，按 `width * 4` 计算。此前的「沿用客户端 bytesperline」补丁方向没有实测收益，已回退，原因见 `research.md` 5.8.1。

RGB 直通：`SurfaceFlinger` 交给编码器的是 `RGBA_8888`。默认路径由 `FormatConverter` 用 libyuv 在 CPU 上转 NV12，1024x768 下 HAL 编码线程会占满一个核。VEPU541 支持 `BGRA8888` 输入并由硬件 CSC 完成 RGB→YUV，因此：

- 驱动声明 `V4L2_PIX_FMT_ABGR32`，配置 BT.601 full→limited CSC，并置 `RBUV_SWAP`（Android RGBA 与 VEPU BGRA 差一次 R/B 交换）；
- Codec2 侧把 `kInputPixelFormat` 改为 `ARGB`，格式一致后 `EncodeComponent` 不再创建 `FormatConverter`，实现零拷贝；
- `configureInputFormat()` 需要先试多平面、再试单平面（RGB 只有单平面变体），`getVideoFrameStride()` 对 RGB 使用 `RGBA_8888` 分配以得到 `width * 4`；
- 驱动的 `queue_setup` 对单平面 ABGR32 返回 `bytesperline * height`，不能沿用 NV12 的 `3/2`。

输入面 usage：`external/v4l2_codec2` 的 `EncodeInterface` 把输入面 usage 声明为只有 `HW_VIDEO_ENCODER`，而 `EncodeComponent` 自己要在 CPU 上映射输入图。CCodec 会把这个声明直接转成 surface 的 gralloc usage，minigbm 在没有 `SW_READ/SW_WRITE` 位时拒绝 `lock()`，编码首帧即返回 `C2_CORRUPTED`。为不改动上游，厂商服务用 `EncoderUsageOverride` 包一层 `C2Component`/`C2ComponentInterface`，只在查询 `C2_PARAMKEY_INPUT_STREAM_USAGE` 时补 `CPU_READ`；组件与接口的其余调用全部转发。

### D7：模块交付

- fragment 增加 `CONFIG_VIDEO_ROCKCHIP_RKVENC=m`；
- `_ORANGEPI3B_MODULE_OUTS` 增加 `rockchip-rkvenc.ko`；
- 模块随厂商启动镜像交付，与现有 GPU/解码模块同一机制；
- 不新增 uAPI，KMI 不受影响。

### D8：HEVC 复用同一驱动与同一套组件，不新增内核改动

驱动在 `rkvenc_capture_fmts[]` 中同时声明 `V4L2_PIX_FMT_HEVC`，HEVC 的
VPS/SPS/PPS 生成、参数集拼接、硬件 CSC 与关键帧控制都与 H.264 共用代码
路径；因此 HEVC 只是用户态组件的扩展，**不新增内核补丁**。

组件侧按以下边界实现：

- 新增组件名 `c2.v4l2.hevc.encoder`，与 H.264 注册在同一个 AIDL store；
- `EncodeInterface` 增加 HEVC 分支：输出 MIME 为 `video/hevc`，profile 由驱动
  菜单决定（只有 `PROFILE_HEVC_MAIN`），level 上报到 `LEVEL_HEVC_MAIN_5_2`；
- 新增 `common/HEVC.h`（`isHEVCProfile`）与 HEVC level 映射，避免与 H.264
  常量混在同一函数里；
- `V4L2Encoder::configureH265()` 设置 profile/level/tier、QP 范围、去块滤波、
  `PREPEND_SPSPPS_TO_IDR=1` 与 `HEADER_MODE=JOINED_WITH_1ST_FRAME`；关键帧
  周期由 Codec2 的 `FORCE_KEY_FRAME` 控制，驱动周期刷新（`HEVC_REFRESH_PERIOD`）
  置 0，避免与 H.264 一样出现两套 IDR 节奏；
- CSD 必须由用户态从码流中提取：Codec2 框架需要 `C2StreamInitDataInfo`，
  而 `extractCSDInfo()` 只认 H.264 的 SPS(7)/PPS(8)。HEVC 增加按 NAL type
  32/33/34 的提取函数，输出 VPS+SPS+PPS，每个 NAL 前带 4 字节起始码；
- `mExtractCSD` 在 H.264 与 HEVC profile 下都要置位，否则框架不会收到 CSD；
- 尺寸声明要覆盖驱动的 P 帧约束（高度大于 64），清单使用 `64x96` 作为下限。

```mermaid
sequenceDiagram
    participant C as EncodeComponent
    participant K as rockchip-rkvenc
    participant F as MediaCodec 框架
    C->>K: S_FMT(HEVC) + 控件
    K->>K: 生成 VPS/SPS/PPS
    C->>K: 提交首帧
    K-->>C: IDR = 参数集 + slice（硬件完成后拼接）
    C->>C: 按 NAL 32/33/34 提取 CSD
    C->>F: C2StreamInitDataInfo(VPS+SPS+PPS)
    K-->>C: 后续 P 帧
    C->>F: 输出码流
```

不引入第二套编码栈：HEVC 与 H.264 使用同一个 `rockchip-rkvenc.ko`、同一个
V4L2 设备与同一份 `media_codecs_c2.xml`，任一组件初始化失败时只需回退到对应
格式的软件编码器。

## Risks / Trade-offs

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| 1080p stride/对齐（实际按 1088） | 花屏或绿边 | C2 层按驱动返回的 stride 传递，不假设宽度；优先在 1088 高度上验证 |
| 驱动为 2026-11 RFC | 后续修复需自行回移 | 固定补丁序列并记录来源 |
| RGB 直通的 CSC 系数 | 颜色偏差 | 使用 MPP 的 BT.601 系数，`RBUV_SWAP` 与 CSC 配对验证 |
| HEVC 路径未实机验证 | 颜色、长会话或码控异常 | 先让软件解码器接受码流，再按 H.264 的验收项复测；异常时只回退 HEVC |
| HEVC 最小尺寸受限 | 高度不超过 64 的 P 帧失败 | 清单声明 `64x96` 下限，框架在能力匹配阶段即拒绝过小尺寸 |
| 补丁与上游漂移 | 升级时需要手工合并 | 补丁目录的 `README.md` 记录三个差异点；上游若新增同等能力则优先采用 |

## Migration Plan

1. 回移驱动与 binding，编译通过；
2. 补 DT、fragment 与模块清单，确认 `rockchip-rkvenc.ko` 进入 dist；
3. 无框架验证：确认 `/dev/video*`、格式枚举、I/P 帧码流可被解码器接受；
4. 接入 C2 AIDL store 与 `media_codecs_c2.xml`；
5. scrcpy 指定 `c2.v4l2.avc.encoder` 验收，对比软编 CPU 与帧率；
6. 驱动补 `sli_crs_en`，确认长会话无偏色；
7. 驱动声明 `ABGR32` 并配置硬件 CSC，Codec2 请求 `ARGB`，确认零拷贝与 CPU 占用；
8. 接入 HEVC：组件注册、`configureH265()`、HEVC CSD 提取、清单条目；
9. 用软件解码器验证 HEVC 码流，再以 scrcpy `--video-codec=h265` 验收颜色、长会话与 CPU；
10. 回退：移除模块或移出编解码器清单，系统回到软件编码；HEVC 单独失败时
    只删除 `c2.v4l2.hevc.encoder` 条目，不影响 H.264。

## Open Questions

- ~~RK3566 是否真有 RKVENC 块~~：已确认。`clk-rk3568.c` 的 `PD_RKVENC` 分组提供三路时钟，`rk3568-cru.h` 提供三路复位，`pm-domains.c` 提供 `RK3568_PD_RKVENC`，厂商 5.10 `rk3568.dtsi` 中 `rkvenc@fdf40000` 与 `iommu@fdf40f00/40` 存在且被厂商 `rk3566.dtsi` 直接继承；
- ~~驱动是否依赖 SRAM/RCB 缓冲~~：已确认不依赖，补丁中无 `sram`/`rcb` 引用，内部缓冲用 `dma_alloc_attrs()`；
- `BITRATE_MODE=CBR` 在 1080p60 下的实际码控精度；
- 是否需要为 scrcpy 的低延迟场景禁用 B 帧（驱动当前只声明 I/P）。
