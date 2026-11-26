# 调研记录：RK3566 硬件 H.264 / HEVC 编码

> 记录时间：2026-11-20
> 目的：为 `orangepi-3b-encode-bringup` 保留选型依据，便于日后复核与维护。
> 引用分级：**A** = 本次直接核实（源码、OpenWrt 补丁、仓库 API）；**B** = 转述但有一手链接（邮件列表、分支、LWN）；**C** = 二手报道，可能已过时。

## 1. 结论摘要

1. 主线 6.18.33 对 RK3566 **没有任何 H.264 编码驱动**，只有 Hantro VEPU121 的 JPEG 编码。
2. RK3566 有两块编码硬件：VEPU121（Hantro）与 RKVENC/VEPU540。厂商实际用于 H.264 的是后者。
3. VEPU121 的 H.264 能力**从未被证实**：唯一一次公开测试失败，且测试者随后撤回了结论。
4. 2026-10 出现按 6.18 编写的 RKVENC v1 **stateful V4L2** 驱动，binding 明确包含 `rockchip,rk3568-rkvenc`，OpenWrt 已携带。
5. 树内 `external/v4l2_codec2` 的编码组件与该驱动的格式、控件逐条对齐，可直接复用。
6. 厂商 MPP 栈可行，但属于三段非上游代码，许可证与安全面成本更高，作为回退方案。

## 2. 硬件块识别

| 块 | 基址 | 能力 | 主线状态 | 厂商驱动 |
| --- | --- | --- | --- | --- |
| VEPU121（Hantro） | `0xfdee0000` | JPEG / H.264 / VP8（TRM 声称；H.264 未证实¹） | 驱动已绑定，仅 JPEG | `vepu`，MPP 仅作 JPEG |
| RKVENC / VEPU540 | `0xfdf40000` | H.264 / HEVC 1080p60 | 无驱动、无节点 | `mpp_rkvenc.c`（v1） |

> ¹ 有调研认为 VEPU121 是 H1 家族中面向 JPEG 的裁剪实例，H.264 寄存器章节只是从家族文档继承，Rockchip 自身未在硅片上验证。该说法未获证实，本变更按「能力未证实」处理。

主线设备树只描述了 VEPU121：

```dts
/* kernel-6.18/common/arch/arm64/boot/dts/rockchip/rk356x-base.dtsi:599 */
vepu: video-codec@fdee0000 {
	compatible = "rockchip,rk3568-vepu";
	reg = <0x0 0xfdee0000 0x0 0x800>;
	...
};
```

RKVENC 在主线只留下 QoS 残留（`qos_rkvenc_rd_m0` 等，位于 `rk356x-base.dtsi:820`），没有设备节点。电源域已就位：

```c
/* kernel-6.18/common/include/dt-bindings/power/rk3568-power.h:28 */
#define RK3568_PD_RKVENC	14
```

时钟门控也已存在（`kernel-6.18/common/drivers/clk/rockchip/clk-rk3568.c:1145` 起的 `ACLK_RKVENC` / `HCLK_RKVENC`）。**A**

## 3. 主线内核现状

### 3.1 Hantro 只实现 JPEG 编码

```c
/* kernel-6.18/common/drivers/media/platform/verisilicon/rockchip_vpu_hw.c:761 */
const struct hantro_variant rk3568_vepu_variant = {
	.enc_fmts = rockchip_vpu_enc_fmts,
	.codec = HANTRO_JPEG_ENCODER,
	.codec_ops = rk3568_vepu_codec_ops,   /* 只有 jpeg_enc_run/done */
	...
};
```

codec 位定义里也没有 H.264 编码位：

```c
/* kernel-6.18/common/drivers/media/platform/verisilicon/hantro.h:34 */
#define HANTRO_JPEG_ENCODER	BIT(0)
#define HANTRO_ENCODERS		0x0000ffff
```

编码格式表已支持多平面 YUV 输入（`V4L2_PIX_FMT_NV12M` / `YUV420M` / `YUYV` / `UYVY`），但码流格式只有 JPEG。**A**

### 3.2 有状态编码框架已经存在

`hantro_v4l2.c` 已实现 stateful M2M 编码路径，包括 `vidioc_encoder_cmd` 与 `V4L2_ENC_CMD_STOP`（第 736、798 行附近）。这意味着「在 hantro 里加 H.264」不需要重写 V4L2 框架，但仍需实现整块 H.264 寄存器编程与参考帧管理。**A**

### 3.3 Rockchip 平台目录没有编码驱动

`kernel-6.18/common/drivers/media/platform/rockchip/` 只有 `rga`、`rkisp1`、`rkvdec`。**A**

## 4. 上游与社区工作

```mermaid
timeline
    title Hantro / Rockchip 编码上游进展
    2021-02 : Bootlin hantro/h264-encoding-v5.11<br/>仅 RK3399、request API、未被接收
    2022-06 : RK3568 VEPU121 实测<br/>码流无法解码
    2022-08 : 测试者撤回结论<br/>「是我移植破坏了驱动」
    2023-11 : Collabora H.264 stateless encoder RFC
    2025-05 : VC8000E stateless RFC<br/>作者自述非常早期
    2026-05 : Paul Kocialkowski stateless encode v1<br/>内核侧 RBSP + CBR 助手
    2026-07 : RK3576 VEPU510 stateful RFC<br/>I 帧可用、P 帧挂起
    2026-10 : RKVENC v1 stateful 驱动进入 OpenWrt 6.18
    2026-11 : RKVENC v1 系列公开发布（11-14）<br/>stateless follow-ups（11-10）<br/>RK3588 VEPU580 RFC 撤回（11-13）
```

### 4.1 Bootlin H.264 编码分支（路线 A 的依据，但不可直接用）

| 项 | 值 | 级别 |
| --- | --- | --- |
| 分支 | `bootlin/linux` → `hantro/h264-encoding-v5.11` | B |
| HEAD | `eacf5601e410`，2021-02-12 | B |
| 基线 | v5.11-rc4，驱动仍在 `staging` | B |
| 用户态 API | V4L2 Request API + 私有 stateless 控制项（`V4L2_CID_STATELESS_H264_ENCODE_PARAMS/RC/FEEDBACK`） | B |
| 配套用户态 | `bootlin/v4l2-hantro-h264-encoder`，命令行 demo，非库 | B |

该分支只实现 RK3399 的 H1，没有 RK3566 variant。**它产出的是 stateless 接口，与树内 `v4l2_codec2` 的 stateful 用法不兼容。**

### 4.2 VEPU121 在 RK3566 上的实测

2022 年的一次 RK3568 测试产出无法解码的码流；测试者随后在同一邮件列表中更正：

> 「我的移植把 hantro 驱动搞坏了……有可能正是这个原因让我以为 VEPU121 不支持 H.264。所以支持与否仍未可知。」

来源（B，未直接抓取，链接可公开访问）：

- 失败报告：`lists.infradead.org/pipermail/linux-arm-kernel/2022-June/753489.html`
- 更正：`lists.infradead.org/pipermail/linux-rockchip/2022-August/033672.html`

此后没有成功报告。**结论应表述为「能力未证实」，而不是「不可用」。**

## 5. RKVENC v1：本变更采用的驱动

### 5.1 来源与固定版本

OpenWrt `target/linux/rockchip/patches-6.18` 中的 `183-*` 系列，作者 Daniel Golle。本次逐文件核实（A）：

| 补丁 | 行数 | 提交 | 日期 | 用途 | 本变更 |
| --- | ---: | --- | --- | --- | --- |
| `183-01` binding | 127 | `a18e130d6caf` | 2026-10-12 | `rockchip,rk3568-rkvenc` / `rv1126-rkvenc` | 采用 |
| `183-02` RV1126 时钟 | 42 | `1a3e37de23fd` | 2026-10-16 | RV1126 PD_VEPU | 跳过 |
| `183-03` 驱动 | 4500 | `8f270f912d74` | 2026-10-16 | stateful V4L2 编码驱动 | 采用 |
| `183-04` RV1126 dts | 92 | `b5aad2a0a9a9` | 2026-10-16 | RV1126 节点 | 跳过 |
| `183-05` OPP binding | 31 | `3abba483e809` | 2026-10-16 | 为 binding 增加 operating-points | 采用 |
| `183-06` 调频 | 640 | `37c56aa3b70a` | 2026-10-16 | devfreq + cooling | 采用 |
| `183-07` RV1126 OPP | 60 | `bb8ac0eccd38` | 2026-10-16 | RV1126 OPP 节点 | 跳过 |
| `183-08` RV1126 NPU | 58 | `00000000`（OpenWrt 折叠） | 2026-10-17 | NPU 绑定 | 跳过 |

> 补丁头部的日期是 author date（2026-10-12/16）；该系列在 lore 上的公开发布是 **2026-11-14**。两者不矛盾，引用时不要混用。

### 5.2 接口形态

`183-03` 的提交说明与代码（A）：

```text
Add a stateful V4L2 memory-to-memory encoder driver for the Rockchip
... using standard V4L2 stateful encoder interface.
```

```c
/* 183-03，格式表 */
{ V4L2_PIX_FMT_NV12, 1 },  { V4L2_PIX_FMT_NV12M, 2 },   /* 输入 */
{ V4L2_PIX_FMT_H264, 1 },  { V4L2_PIX_FMT_HEVC, 1 },     /* 输出 */

/* 控件 */
V4L2_CID_MPEG_VIDEO_BITRATE_MODE   /* CBR */
V4L2_CID_MPEG_VIDEO_BITRATE
V4L2_CID_MPEG_VIDEO_GOP_SIZE
V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME
```

内核负责 SPS/PPS、参考帧与帧级码控，用户态只做普通 M2M；不新增 uAPI。

### 5.3 驱动结构（18 个新文件，A）

```text
drivers/media/platform/rockchip/rkvenc/
  rkvenc.c                /* 设备/时钟/复位/IOMMU 生命周期 */
  rkvenc-v4l2.c           /* stateful M2M 前端 */
  rkvenc-rc.c             /* 码率控制 */
  rkvenc-ref.c            /* 参考帧管理 */
  rkvenc-gop.c            /* GOP / IDR 节奏 */
  rkvenc-nal.c/.h         /* NAL 封装 */
  rkvenc-h264.c           /* H.264 头生成 */
  rkvenc-hevc.c           /* HEVC 头生成 */
  rkvenc-vepu541*.c/.h    /* VEPU540/541 寄存器编排 */
  rkvenc-dvfs.c           /* devfreq + OPP + cooling（183-06 新增） */
```

Kconfig（A）：

```text
config VIDEO_ROCKCHIP_RKVENC
	tristate "Rockchip RKVENC (vepu540/vepu541) H.264/HEVC encoder"
	depends on ARCH_ROCKCHIP || COMPILE_TEST
	depends on VIDEO_DEV
	select MEDIA_CONTROLLER
	select VIDEOBUF2_DMA_CONTIG
	select V4L2_MEM2MEM_DEV
```

### 5.4 资源依赖（A）

- 三路时钟 `axi` / `ahb` / `core`，三路复位；
- `RK3568_PD_RKVENC` 电源域；
- 通过 IOMMU 访问内存，binding 声明双 MMU；BSP 里该 MMU 的 compatible 是 `rockchip,iommu-v2`，主线只认 `rockchip,iommu` 与 `rockchip,rk3568-iommu`，回移时必须按后者描述；
- 内部缓冲用 `dma_alloc_attrs()` 分配，**不依赖 SRAM/RCB**（补丁中无 `sram`/`rcb` 引用），因此不需要额外的 `rockchip,sram` 节点；
- `183-06` 使用 devfreq + OPP + thermal cooling。

### 5.5 已实测范围（B）

作者在 RV1126 上做了长时间、多分辨率的实际编码，并在 2026-10 进入 OpenWrt 的 6.18 补丁目录。**RK3566 尚未由作者验证**，这是本变更的主要未知项。

### 5.6 回移到 6.18.33 的处理记录（2026-11-20，A）

补丁在板级 `kernel-6.18`（6.18.33，分支 `orangepi-3b`）上的实际应用结果：

| 点 | 现象 | 处理 |
| --- | --- | --- |
| `183-01`、`183-05`、`183-06` | 全部 hunk 原样命中 | 直接 `git am` |
| `183-03` 的 `rockchip/Kconfig`、`rockchip/Makefile` | 补丁上下文含 `rkcif/`、`rkisp2/`，AOSP 树没有这两个目录 | 在 `rkvdec` 之后手工补 `rkvenc` 两行；其余 18 个文件命中 |
| `git am` 的原子性 | Kconfig 一处失败时整篇不落盘，`--continue` 只会提交手工改动 | 改用 `git apply --reject` 全量落盘后再补两行，按原作者与日期提交 |
| 模块名 | 复合对象名是 `rockchip-rkvenc.ko`，不是 `rkvenc.ko` | 模块清单登记 `drivers/media/platform/rockchip/rkvenc/rockchip-rkvenc.ko` |
| IOMMU compatible | BSP 用 `rockchip,iommu-v2` | 改为主线 `rockchip,rk3568-iommu`（40-bit ops），双 bank 与双中断由主线 `rockchip-iommu.c` 的 `num_mmu`/`num_irq` 支持 |
| 依赖的 Kconfig | 来自实际构建缓存的 `.config`：`MEDIA_SUPPORT`、`VIDEO_DEV`、`MEDIA_CONTROLLER`、`V4L2_MEM2MEM_DEV`、`VIDEOBUF2_DMA_CONTIG`、`PM_DEVFREQ`、`DEVFREQ_GOV_SIMPLE_ONDEMAND`、`PM_OPP` 全为 `=y` | 只需新增 `CONFIG_VIDEO_ROCKCHIP_RKVENC=m` 与一个模块条目 |
| 频率调节 | 驱动在节点缺少 `operating-points-v2` 时直接跳过 devfreq | SoC dtsi 提供 297/400 MHz OPP 表与 `#cooling-cells`，板级补 `venc-supply = <&vdd_logic>` |
| API 存在性 | `devm_reset_control_bulk_get_exclusive`、`v4l2_m2m_mark_stopped`、`dma_alloc_attrs`、`thermal_of_cooling_device_register`、`vb2_dma_contig_*`、`devm_pm_opp_set_config` | 均在 6.18.33 中存在且已导出，无需修改补丁 |
| API 签名变更 | `v4l2_m2m_buf_copy_metadata()` 在 6.18 起要求第三个参数 `copy_frame_flags` | 驱动随后自行设置 `KEYFRAME`/`PFRAME`，按文档传 `false`；其余 62 个 `v4l2_*`/`vb2_*`/`devfreq_*`/`dev_pm_opp_*` 符号的声明均能对上 |
| KMI 导出 | 板级 GKI 开启 `trim_nonlisted_kmi`，首次构建报 34 个符号不在白名单，模块无法加载 | 在 `gki/aarch64/symbols/6xyun` 增加 `# required by rockchip-rkvenc.ko` 分组，逐项确认树内存在 `EXPORT_SYMBOL`，随后重建 GKI |

### 5.7 与有状态客户端的接口契约（2026-11-20，A）

回移后的驱动在设备上与 `external/v4l2_codec2` 联调时，暴露出两处「驱动通过 V4L2 一致性检查、但客户端仍无法工作」的缺口，均已在本变更内补齐：

| 缺口 | 证据 | 处理 |
| --- | --- | --- |
| 缺少 `VIDIOC_S_SELECTION` / `VIDIOC_S_CROP` | 设备日志 `V4L2Encoder: Failed to crop to specified visible rectangle`，随后 `EncodeComponent: Failed to initialize encoder`；客户端在 `configureInputFormat()` 里无条件声明可见矩形，先试 `S_SELECTION`，再退 `S_CROP`+`G_CROP` | 驱动补 `g_selection`/`s_selection`（`local-01`）。硬件按协商尺寸出流、无编码前裁剪级，因此只接受与协商尺寸一致的矩形，更小的矩形返回 `-EINVAL` 并打印一次告警 |
| seccomp 基础策略不含编码线程所需调用 | 服务收到 `SIGSYS` 并被 init 反复重启；编码线程启动即需要 `eventfd`、libchrome 消息泵的 `timerfd_*`、`ALooper` 的 `epoll_*` | 增加附加策略 `android.hardware.media.c2-extended-seccomp_policy`，由 `libavservices_minijail` 与基础策略拼接加载 |

| 输入面 usage 与实现不符 | 首帧日志 `Attempted to lock() a buffer that was not allocated with a BufferUsage::CPU_* usage.` + `Failed to get input block's layout` + `Component "c2.v4l2.avc.encoder" returned error: 0xe`；组件声明 `HW_VIDEO_ENCODER` 却在 CPU 上 `block.map()` | 不改上游，服务内用 `EncoderUsageOverride` 包装组件与接口，在查询 `C2_PARAMKEY_INPUT_STREAM_USAGE` 时补 `CPU_READ` |
| 驱动覆盖客户端指定的行跨度 | 理论上会让逐行读错位置（亮度漂移、色度按错误跨度落进亮度区）。实测 1024 宽度下 gralloc 跨度与 `ALIGN(width,16)` 相同，未触发；属预防性修复 | 驱动改为沿用 `S_FMT` 的 `bytesperline`（旧 `local-02`，后已回退） |

结论：只按上游补丁交付驱动并不足以让 AOSP 的 Codec2 客户端工作，V4L2 驱动的「可选 ioctl」实际是客户端强依赖项；同样，上游组件的参数声明也必须与它自己的内存访问方式一致。

### 5.8 编码画面整体偏品红（2026-11-21，A，未闭环）

链路跑通后，画面几何、缩放、码流长度均正常，但整体偏品红；纯白界面录出粉色，偏色程度随画面亮度变化。这说明硬件取到的色度数据与亮度相关，而不是恒定中性值。

已排除的可能：

| 假设 | 排除依据 |
| --- | --- |
| 行跨度不一致 | gralloc 给出 `inc=1024`，与驱动 `ALIGN(1024, 16)` 相同；只把 1024 换成非对齐宽度才可能触发（当时的旧 `local-02` 已回退） |
| 色度平面偏移不一致 | 探针日志 `probe nv12 planes: u-y=786432 v-y=786433 (driver assumes 786432)`，与驱动用 `bytesperline * height` 推出的值完全相等 |
| CPU 写缓存未回写 | 平台 CPU 映射为 write-combined（`rockchip_drm_gem_object_mmap()` 里 `pgprot_writecombine()`），写入直达内存；且现象在连续帧上稳定，不会自愈 |
| 源寄存器未落到硬件 | 首帧回读 `fmt=0x00000018 strid=0x04000400 src0=0xffe00000 src1=0xffec0000 src2=0xffec0000`，`src1 - src0 = 0xC0000`，与软件配置一致 |
| 色彩矩阵 / U-V 顺序 / 取值范围 | 纯色画面下色度恒定，顺序或矩阵错误不会把白色变成粉色 |
| `ADR_SRC2` 未设置 | 与 MPP 对齐后（旧 `local-03`，已回退）现象不变 |
| `SRC_FMT` bit7 取反（按 vepu540c/vepu510 的彩色取值写 `0x98`） | 寄存器回读为 `fmt=0x00000098`，随后编码超时（`RKVENC encode timed out`），并伴随 GPU 侧 `panfrost ... sched timeout`。MPP 的 HAL 注册表显示 `hal_h264e_vepu541.c` 的 `soc_type` 覆盖 `RK3566/RK3567/RK3568`，而 `hal_h264e_vepu540c.c` 只覆盖 `RK3528/RK3562`，即 RK3566 走 vepu541 布局与语义，`out_fmt_cfg=0` 才是彩色。该方向否定 |

当前证据指向「硬件读色度的位置不在 `ADR_SRC1` 指向处」。为区分「硬件忽略 `ADR_SRC1`」与「`ADR_SRC1` 处数据不对」，旧 `local-04` 增加了三项一次性诊断：首帧寄存器回读（含 `src1-src0` 差值）、经 IOMMU 翻译后 dump 亮度/色度平面头 8 字节、以及 module 参数 `bringup_chroma_mode` 在运行时切换色度地址取法（指向 `src0`、只写平面偏移、指向亮度中部），通过画面是否变化判定硬件是否使用该寄存器。

首轮结果（2026-11-21）：`bringup_chroma_mode=1`（`src1=src0`）与 `3`（`src1=src0+stride*height/2`）都让画面**变绿**，即色度被解成 `U=V=16`——正是 BT.601 limited range 下 `(Y,Cb,Cr)=(16,16,16)` 解出的绿色。这证明两点：硬件**确实使用** `ADR_SRC1`；且 `src1` 是**绝对地址**（模式 2 只写平面偏移导致无输出，即未映射 IOMMU 地址）。因此问题不在寄存器语义，而在「`src0 + stride*height` 处的内容不是转换器写出的色度」。

第二轮 dump 暴露两个与几何相关的事实：`planes=2`，即客户端用的是 **NV12M**（`V4L2Device::preferredInputFormat()` 对编码器优先返回 `NV12M`）；`vb2_plane_size()` 读到 786432，等于 `bytesperline * height`，与两平面格式下 plane 0 的长度一致。`getGraphicBlockInfo()` 返回的 `cb/cr` 是相对 `y` 的偏移，因此客户端给出的 `data_offset` 语义成立。

但多偏移 dump 的读数自相矛盾：输出缓冲头全 0（无 H.264 起始码），色度偏移处出现疑似指针的数据。结论是内核侧「IOMMU 翻译 + 线性映射」这条取样路径不可信，已撤销（旧 `local-04` 连同临时 KMI 符号一并移除）。改在厂商侧用可控实验取证：`EncoderUsageOverride` 增加自转换（`debug.rkvenc.selfconv`），自己把 RGB 转成 NV12 并打印真实的 `uv-y`、`strideY`、`strideUV`；同时支持 `debug.rkvenc.chroma_u/chroma_v` 强制色度值，并在下一帧回读上一帧色度，用于判定「写进去的数据在硬件读取时是否仍在」。

实验结果（2026-11-21，A）：自转换块 `uv-y=786432`、`strideY=strideUV=1024`，与驱动假设完全一致；强制色度后回读仍是写入值，说明数据未被覆盖。把整块色度强制为 `0x80/0x80` 后画面仍偏粉红，而强制为 `0x40/0xC0` 后画面变为均匀黄色。以 Y=0xDD 代入 BT.601 limited range 反算可知：**U（Cb）确实取自色度平面，V（Cr）表现得像取自亮度平面**（`0x40/0xC0` → 黄；`0x80/0x80` + Cr≈0xDD → 粉红，两者与截图一致）。截图里文字边缘的彩色块也符合「色度随亮度变化」而非均匀色度。

### 5.8.1 寄存器位定义的修正与颜色相关增量回退（2026-11-22，A）

MPP 的 `hal_h264e_vepu541_reg.h` 给出 `SRC_FMT`（`0x044`）的完整位定义：

| 位 | 字段 | 含义 |
| --- | --- | --- |
| 0 | `alpha_swap` | RGB 输入的 alpha 位置互换 |
| 1 | `rbuv_swap` | 1 = U/V 互换（NV21），0 = NV12 |
| 5:2 | `src_cfmt` | `6` = YUV420SP |
| 6 | `src_range` | 0 = limited `[16:235]/[16:240]`，1 = full `[0:255]` |
| 7 | `out_fmt_cfg` | 1 = 重建帧为 YUV400 |

因此，早期把 `0x98` 当作「彩色取值」写进该寄存器是错的：`0x98` 的 bit7 为 1，
即 `out_fmt_cfg=1`（YUV400），这解释了当时编码超时并伴随 GPU 侧
`panfrost ... sched timeout` 的现象。NV12 输入的正确值是 `0x18`（`cfmt=6`，
limited range），与驱动 183-03 的原始写法一致，该方向彻底否定。

同时回退三处颜色相关增量：

| 旧补丁 | 内容 | 回退原因 |
| --- | --- | --- |
| `local-02` | 沿用客户端 `bytesperline` | 本机 gralloc 跨度与 `ALIGN(width, 16)` 同为 1024，不改变实际行为 |
| `local-03` | NV12 下 `ADR_SRC2` 指向色度地址 | 与 MPP 一致，但不影响色度取址 |
| `local-04` | `bringup_cfmt` / `bringup_strd1` 运行时参数 | 临时诊断代码 |

回退后仅保留 `local-01`（selection ioctl）与重排后的 `local-02`（slice 跨行使能修复）。
参数集后置拼接的修复已合入板级内核的适配提交，不再占用本地补丁编号。

### 5.8.2 与 MPP vepu541 的逐项比对（2026-11-22，A）

把 `hal_h264e_vepu541.c` 的实际写法与驱动逐项对齐，以下项目完全一致：

| 项目 | MPP | 驱动 |
| --- | --- | --- |
| 输入格式编码 | `VEPU5xx_FMT_YUV420SP` = 6 | `RKVENC_SRC_FMT_CFMT_NV12` = 6 |
| 亮度跨度 | `src_strd0 = hor_stride` | `stride[0] = bytesperline` |
| 色度跨度 | 420SP 时 `src_strd1 = y_stride`（不是 `y_stride/2`） | `stride[1] = bytesperline` |
| 色度地址 | `adr_src1 = adr_src2 = fd_in + hor_stride * ver_stride` | `plane[1] = plane[0] + bytesperline * height` |
| CSC 矩阵 | 仅 RGB 输入时写 `reg018..reg021` | 未写（默认 0） |
| 字节序 | `src_bus_edin = 0` | `DTRNS_MAP` 默认 0 |

驱动的首帧回读也与此吻合：`fmt=0x18`、`strid=0x04000400`、
`src1 - src0 = 0xC0000`（= 1024 × 768）。

结论：**寄存器层面已经与 MPP 等价，继续扫寄存器不会再产生新信息。**
偏色只可能来自「送入硬件的像素数据」或「码流之后的解码环节」，
下一步应先区分这两者，而不是继续改驱动。

### 5.8.3 H.264 色度 DC 预测跨行失配（2026-11-22，A，已修）

除了偏色，画面还有明显的「乱码」痕迹。乱码把问题从「色度参数不对」拉回到
「色度数据/预测路径」。逐层排除后，根因是驱动漏写了一个 `reg023` 的使能位。

**排查过程（每一步都有实测证据）**：

| 假设 | 证据 | 结论 |
| --- | --- | --- |
| 输入不是 NV12 | `input gralloc: format=0x1`（RGBA_8888），但 `FormatConverter` 会转成 NV12；驱动侧 `data_offset=786432` 只可能来自 NV12 的色度偏移 | 否定 |
| 色度地址算错 | 驱动把输入 buffer `vmap` 后读到 `uv0=80 uv1=80 uv_r1=80`，`size=1179648`、`off=786432` | 否定 |
| `data_offset` 重复叠加 | `plane[1]` 的 dma-buf 实际大小就是 1179648，叠加 786432 后正好落在色度平面 | 否定（此前按此假设做的补丁方向错误，已删除） |
| 输入没写进 UV 平面 | 自转换路径回读 `prev UV=8080…`，码流仍偏 | 否定 |
| 寄存器与 MPP 有差异 | 逐项比对 cfmt、strd、adr、CSC、endian、KLUT、qnt_bias、vthd、去块，全部一致 | 需要做差集 |

**根因**：把 MPP `hal_h264e_vepu541.c` 写过的寄存器与驱动写过的做差集，发现
`reg023`（`0x05c`）的 `sli_crs_en`（bit31）只有 MPP 写了：

```c
/* MPP setup_vepu541_normal()，无条件 */
regs->reg023.sli_crs_en = 1;
```

驱动从 183-03 移植时漏掉，`rkvenc_img` 清零后该位一直为 0。

该位为 0 时，H.264 编码器的色度 DC 预测在宏块行边界不再按标准的左/上邻居
规则连续，上一行的色度 DC 被错误地带入下一行并逐行累积。色度是差分编码，
偏差随行号放大，最终饱和到 255；亮度块结构不同，受影响很小，因此几何和
亮度看起来一直正常。

**码流取证**：解码 60 帧，U/V 的第一行为 128，之后逐行从 131 漂到 255：

```text
行   U均值  V均值
  0   131.0   127.0
  8   189.3   182.3
 16   246.5   237.5
 24   254.3   250.2
 40+  252~255  饱和
```

**修复**（`local-02`）：在 H.264 寄存器镜像里补上与 MPP 一致的使能位：

```c
rkvenc_img_l1(img, RKVENC_SLI_CRS, RKVENC_SLI_CRS_EN);
```

现场验证后画面颜色恢复正常。

### 5.9 编码会话在数秒到数分钟后被拆（2026-11-22，A，已修）

**症状**：硬件编码链路能出画面，但不定时长后 scrcpy 报 `[FFmpeg] no frame!` 与
`could not send video packet: Invalid data found when processing input`，随后解码失败、
会话被拆。软件编码不复现；`dmesg` 全程干净，无超时、无 IOMMU 报错。

**取证方式**：厂商侧把每个输出工作项的字节原样写入 `/data/misc/rkvenc/stream.h264`
（8 MiB 环形缓冲，超容量后从头覆盖），并对每个包扫描 Annex-B 起始码打印 NAL 类型
序列，日志形如：

```text
out pkt #391 idx=390 size=30644 nals=[7,8] head=00000001,6742c028 ... dumped=3016062
out pkt #394 idx=395 size=0 nals=[-] ... result=2
```

前三行为正常包（`nals=[7,8,5]` 为首个 IDR，其后每包 `nals=[1]`），到 `idx=390`
这个 IDR 只剩 `[7,8]`，紧跟着全部工作项变成 `size=0 result=2`（组件被拆）。

**码流比对**：一次 134 秒的会话里共 14 个 IDR，逐个检查参数集之后的第一个起始码：

| IDR | 头长度 | PPS 之后的第一个起始码偏移 |
| --- | --- | --- |
| 前 13 个 | 35 | 35（`00 00 00 01 65`，正常） |
| 第 14 个 | 35 | 无；`[35, 64)` 全是 0，数据从 64 才开始且不带起始码 |

64 正是 cache line / write-combine 单元的边界，35 是 SPS+PPS 的长度。

**根因**：`JOINED_WITH_1ST_FRAME` 模式下，驱动在**启动硬件之前**用 CPU 把 SPS/PPS
写进 capture 缓冲的 `[0, 35)`，硬件随后从 `base + hdr_len` 开始写码流。这次 35 字节
的拷贝会把整条 64 字节 cache line 弄脏（尾部 29 字节是内存里原有的 0）。当脏行在
硬件 DMA **之后**才回写时，`[35, 64)` 被覆盖成 0，正好吃掉切片 NAL 的起始码与
slice header 前 26 字节。是竞态，所以每次都在某个周期性 IDR 上撞中，表现为
「必挂但时间不定」。

**修复**（已合入板级内核的适配提交，不再作为独立补丁）：把拼接挪到硬件完成之后。

- `device_run()` 只记录 `cur_prepend`，硬件从偏移 0 开始写，`bs.size` 预留 `hdr_len`；
- `finish_job()` 在 `state == DONE` 时把码流整体上移 `hdr_len` 再写入参数集
  （重叠区用自实现的倒序拷贝，`memmove` 不在 GKI 设备符号表里，未签名模块不可用），
  让 CPU 成为最后一个写这块内存的人，延迟回写只会写回同样的内容；
- 拼接后调用 `dma_sync_single_for_device()`，保证客户端映射可见；
- `SEPARATE` header 路径的 CSD 缓冲同样补一次 sync（该缓冲之后还会被硬件复用）。

**调试副作用记录**：诊断代码最初用 `pwrite(2)` 写环形缓冲，进程被
`SIGSYS` 杀掉（`pwrite64` 不在 Codec2 服务的 seccomp 白名单里，
见 `frameworks/av/media/codec2/hal/services/seccomp_policy/`），
文件只剩 `ftruncate` 造成的 8 MiB 空洞。改用白名单内的 `lseek` + `write`。


### 5.10 HAL 编码线程占满一个核：RGBA 直通（2026-11-22，A，已修）

**现象**：功能正常后，`top` 显示 Codec2 服务常驻 80~100%，投屏在默认分辨率下卡顿。

**定位**：

```text
$ top -H -b -n 1 -p $(pidof android.hardware.media.c2-service-6xyun)
2180 mediacodec 103  EncodeComponent
2191 mediacodec   0  V4L2DeviceThread
```

编码任务线程满载、V4L2 线程空闲，说明瓶颈不在驱动等待，而在
`EncodeComponent` 内部的格式转换。`--max-size 512` 后降到约 61%，与像素数
大致成比例，进一步确认是每帧的 CPU 转换。

`SurfaceFlinger` 交给编码器的是 `RGBA_8888`（`format=0x1`、`rowInc=4096`），
`FormatConverter` 用 libyuv 先写 I420 再 `MergeUVPlane` 成 NV12。1024x768
下一帧约 4.5 MB 读写，60fps 约 270 MB/s。

**方案**：VEPU541 原生支持 `BGRA8888` 输入，RGB→YUV 由硬件 CSC 完成。
让驱动声明 `V4L2_PIX_FMT_ABGR32`，Codec2 侧请求 `ARGB`，两边格式一致后
`EncodeComponent` 不再创建 `FormatConverter`，实现零拷贝。

| 层 | 改动 |
| --- | --- |
| 驱动格式表 | 增加 `V4L2_PIX_FMT_ABGR32`（单平面） |
| 驱动寄存器 | `cfmt=0`（BGRA8888）、`RBUV_SWAP`、BT.601 full→limited CSC |
| 驱动 `device_run()` | RGB 不写 `ADR_SRC1/2` |
| 驱动 `queue_setup` | ABGR32 返回 `bpl * height` |
| Codec2 | `kInputPixelFormat = ARGB`，`configureInputFormat` 单平面回退，`getVideoFrameStride` 用 `RGBA_8888` |

**踩坑**：

1. `Fourcc::fromVideoPixelFormat(ARGB, false)` 在多平面分支里对 ARGB 直接
   返回空，导致 `ABGR32` 从未被尝试，直接回退到 NV12M。必须再试
   `singlePlanar=true`。
2. `getVideoFrameStride()` 对 RGB 仍按 `YCBCR_420_888` 分配，返回 1024，
   与 C2 buffer 的 4096 不一致。改为 `HPixelFormat::RGBA_8888`。
3. 驱动的 `queue_setup` 对单平面默认按 NV12 的 `bpl*h*3/2` 上报尺寸，
   客户端只提交 `bpl*h`，vb2 的 `__qbuf_dmabuf` 直接 `-EINVAL`。
4. 树内 RGA 是 V4L2 驱动，没有 `/dev/rga` 和 `librga`，所以不能走
   `librga` 路线；`/dev/video*` 里的 V4L2 RGA 也需要自己写用户态封装，
   不如让 VEPU 直接吃 RGBA。

**结果**：`EncodeComponent` 线程降到接近 0%，1024x768 也能稳定运行；
颜色由硬件 CSC 输出，`RBUV_SWAP` 与 CSC 系数配对后与 YUV 路径一致。

### 5.11 上游清洁策略（2026-11-22，A）

本地改动分布在三个仓库，各自用不同机制保持上游干净：

| 仓库 | 机制 | 说明 |
| --- | --- | --- |
| `kernel-6.18/common` | 板级提交 + 补丁序列 | 上游 183 补丁合并为一个提交；板级适配（设备树、KMI、selection、参数集、sli_crs、RGBA）合入同一个提交；`vendor/6xyun/source/patches/kernel/rkvenc-v1/` 保存增量副本用于对照 |
| `external/v4l2_codec2` | 本地补丁 | 三个文件的改动保存在 `vendor/6xyun/source/patches/aosp/external/v4l2_codec2/`，由 `apply-patches.sh` 幂等应用；上游不提交本地修改 |
| `vendor/6xyun/source` | 独立仓库 | `EncoderUsageOverride`、Codec2 服务、补丁目录都提交在这里 |

不采用 overlay 或 vendor fork 的原因：overlay 覆盖完整文件，上游仍然显示
修改；vendor fork 会触发 Soong 的 visibility 问题（`vendor/6xyun/source` 是软链接，
模块路径被规范化成 `device/...`，不在 `libchrome` 的允许范围内）。补丁方式
只在上游工作区留下 `git apply` 的三处修改，`repo sync` 后自动重放，
rebase 前执行 `git checkout -- .` 即可恢复干净。

### 5.12 HEVC 编码可行性（2026-11-22，A）

结论：HEVC 可以复用当前驱动与同一套 Codec2 组件，**内核不需要改动**，
缺口全部在 `external/v4l2_codec2` 的编码路径与厂商注册表。

#### 5.12.1 驱动侧已完整

| 能力 | 证据 |
| --- | --- |
| 输出格式 | `rkvenc_capture_fmts[]` 同时声明 `V4L2_PIX_FMT_H264` 与 `V4L2_PIX_FMT_HEVC`（`kernel-6.18/common/drivers/media/platform/rockchip/rkvenc/rkvenc-v4l2.c`） |
| 控制项 | `V4L2_CID_MPEG_VIDEO_HEVC_PROFILE/LEVEL/TIER/LOOP_FILTER_MODE/LF_BETA/LF_TC/STRONG_SMOOTHING/TMV_PREDICTION/MAX_NUM_MERGE_MV_MINUS1/MIN_QP/MAX_QP/I_FRAME_QP/P_FRAME_QP/REFRESH_PERIOD/REFRESH_TYPE` |
| 参数集 | `rkvenc_hevc_setup()` 生成 VPS/SPS/PPS，`rkvenc_hevc_headers_write()` 按 32/33/34 顺序输出（`rkvenc-nal.c`） |
| 参数集拼接 | `rkvenc_device_run()` 的 `header_mode` 与 `prepend_spspps` 分支不区分编码格式，HEVC 与 H.264 共用 |
| 硬件 CSC | `rkvenc_buffers_build()` 与编解码格式无关，HEVC 同样接受 `ABGR32` |
| 块尺寸 | HEVC 按 64x64 CTU 计算 `blocks`/`qp_blocks`，重建缓冲额外需要 CMV（`rkvenc_vepu541_slot_sizes()`） |
| 关键帧 | `FORCE_KEY_FRAME` 与 `GOP_SIZE` 对两种格式都生效 |

驱动对 HEVC 有两条独立约束，需在能力声明中体现：

- `rkvenc_frame_check()`：`!f->intra && h <= 64` 时返回 `-EINVAL`（一 CTU 行高的
  P 帧解码错误），因此 HEVC 的可见高度必须大于 64；
- `rkvenc_start_streaming()` 的小尺寸限制只针对 H.264，HEVC 不受
  `ALIGN(width,16) <= 32` 约束。

#### 5.12.2 上游 `external/v4l2_codec2` 的缺口

已具备、无需改动的部分：

- `VideoCodec::HEVC` 与 `VideoCodecToString()` 已存在；
- `V4L2Device::c2ProfileToV4L2PixFmt()` 已把 `PROFILE_HEVC_MAIN..PROFILE_HEVC_3D_MAIN`
  映射到 `V4L2_PIX_FMT_HEVC`；
- `queryC2Profiles()` 已支持 `V4L2_CID_MPEG_VIDEO_HEVC_PROFILE`，驱动菜单只有
  `MAIN`，因此组件只上报 `PROFILE_HEVC_MAIN`；
- `v4L2ProfileToC2Profile()`、`v4L2LevelToC2Level()` 已有 HEVC 分支；
- `HEVCNalParser` 已实现 `type()`（NAL type = `(byte0 & 0x7e) >> 1`）。

缺口：

| 位置 | 现状 | 需要 |
| --- | --- | --- |
| `V4L2ComponentCommon` | 只有 `kH264Encoder/kVP8Encoder/kVP9Encoder` | 新增 `kHEVCEncoder = "c2.v4l2.hevc.encoder"`，并加入 `isValid/isEncoder/getCodec` |
| `V4L2ComponentStore` | 只注册 H.264/VP8/VP9 encoder | 注册 HEVC encoder（厂商 store 自己构建，保持两处一致） |
| `EncodeInterface::Initialize` | 只处理 H264/VP8/VP9 | 新增 HEVC 分支：`MEDIA_MIMETYPE_VIDEO_HEVC`、profile/level 参数与 setter |
| `V4L2Encoder::configureDevice` | 只对 H.264 调 `configureH264()` | 新增 `configureH265()`：profile/level/tier、QP、loop filter、header mode、`PREPEND_SPSPPS_TO_IDR` |
| `EncodeHelpers` | `extractCSDInfo()` 只认 H.264 SPS(7)/PPS(8) | 新增 HEVC CSD（VPS=32、SPS=33、PPS=34），CSD 必须带 4 字节起始码 |
| `V4L2EncodeComponent::initializeEncoder` | `mExtractCSD = isH264Profile(profile)` | HEVC 也要置位，否则框架拿不到 CSD |
| `EncodeComponent::onOutputBufferDone` | 固定调 H.264 的 `extractCSDInfo()` | 按 profile 分派到 HEVC 版本 |
| `media_codecs_c2.xml` | 只有 `c2.v4l2.avc.encoder` | 新增 `c2.v4l2.hevc.encoder`，`type="video/hevc"` |
| vendor `service.cpp` | 只注册 `kH264Encoder` | 注册 `kHEVCEncoder`，复用同一个 usage 包装工厂 |

#### 5.12.3 HEVC 参数集后置不受影响

H.264 的会话中断根因是「启动硬件前用 CPU 写 SPS/PPS，脏 cache line 延迟回写
覆盖 slice header」。该修复放在 `rkvenc_device_run()` 与 `rkvenc_finish_job()`，
按 `header_mode` 分支而不按编码格式分支，因此 HEVC 自动获得同样的保护。

`PREPEND_SPSPPS_TO_IDR` 在驱动中对两种格式都生效。HEVC 侧将它置 1 后，
每个 IDR 都带 VPS/SPS/PPS，Codec2 不需要在用户态缓存和注入参数集，
`mInjectParamsBeforeIDR` 保持 `false`。

#### 5.12.4 能力与限制

- Profile：仅 `PROFILE_HEVC_MAIN`（Main 8-bit 4:2:0），驱动菜单没有 Main 10；
- Level：驱动菜单 `LEVEL_1..LEVEL_5_2`，Codec2 侧上报到 `LEVEL_HEVC_MAIN_5_2`；
- 尺寸：`VERSION.pic_size` 决定上限，RK3566 为 1920x1088，与 H.264 一致；
- 最小尺寸：受 `rkvenc_frame_check()` 的 HEVC P 帧约束，高度必须大于 64，
  清单中按 `64x96` 声明；
- 码率：与 H.264 共用 `V4L2_CID_MPEG_VIDEO_BITRATE`，上限 40 Mbps；
- 不支持：10bit、Main Still Picture、B 帧、ROI、secure encode。

#### 5.12.5 代价评估

| 项 | 结论 |
| --- | --- |
| 内核改动 | 无 |
| 上游补丁规模 | 约 6 个文件、新增 1 个 `HEVC.h`，与现有 H.264 改动同属一个补丁目录 |
| 厂商侧改动 | `service.cpp` 增加一行注册、`media_codecs_c2.xml` 增加一个条目 |
| 风险 | HEVC 寄存器路径只有上游/实验室验证，没有本板实测；颜色、长会话、码率控制需要按 H.264 的验收项重跑 |

## 6. 厂商 MPP 栈（回退方案）

### 6.1 仓库状态（A，GitHub API 于 2026-11-20 查询）

| 仓库 | `pushed_at` | 默认分支 | stars | archived | GitHub 识别的 license |
| --- | --- | --- | ---: | --- | --- |
| `rockchip-linux/mpp` | 2026-11-03 | `develop` | 1113 | false | 无 |
| `HermanChen/mpp` | 2026-11-03 | `develop` | 315 | false | 无 |

两个仓库的 `LICENSES/` 目录包含 `Apache-2.0` 与 `MIT`（A，Contents API）。**GitHub 未识别出标准许可证，不等于没有许可证**；但「有源码」也不等于「有明确授权」，对外分发前仍需法务确认。

用户态最新 tag 为 **1.1.0（2026-08-11）**。1.1.0 引入了 `kmpp` 一族新接口，用户态/内核接口仍在演进；若日后走 MPP 路线，应锁定 tag 而不是跟随 `develop`。

### 6.2 DMCA 事件（B/C）

2025-12 有 FFmpeg 贡献者对原仓库提出版权通知，仓库一度不可用，2026 年恢复。通知点名的文件集中在 AV1/H.265/VP9 的**解码** parser；H.264 编解码与编码器 HAL 不在名单内。相关链接：

- DMCA 通知原文（C，未直接抓取）：`github.com/github/dmca/blob/master/2025/12/2025-12-18-ffmpeg.md`
- 案例复盘（C）：`haksungjang.github.io/en/blog/2026/02/20/rockchip-and-ffmpeg-a-license-dispute-case-study/`

### 6.3 内核驱动规模（B）

厂商 `drivers/video/rockchip/mpp/` 全目录约 2.2 万行；RK3566 H.264 所需最小子集约 6.5k 行（`mpp_service.c`、`mpp_common.c`、`mpp_iommu.c`、`mpp_rkvenc.c` 等）。

公开的 6.18 前向移植（`github.com/yisding/rock-5b-ysp`）只覆盖 RK3588 的 `rkvenc2`，并明确排除了 legacy VPU、VEPU1/2 与 **RKVENC v1**——也就是 RK3566 需要的这一支。同一工程记录了 18 项 WARN/oops，其中 **5 项是非特权内核堆破坏**（B）。

### 6.4 不采用的原因

| 维度 | RKVENC V4L2 | MPP |
| --- | --- | --- |
| 接口 | 标准 V4L2 | 私有 ioctl |
| 用户态 | 树内 `v4l2_codec2` | `libmpp` + 自写组件 |
| 许可证 | GPL 内核 | 编码器 Apache-2.0，组件无 LICENSE |
| 安全面 | 主线风格 | 已知非特权可达的堆破坏 |
| 6.18 先例 | 驱动本身即 6.18 | 仅 RK3588 |

## 7. Android 侧现状

### 7.1 树内 v4l2_codec2 是 stateful（A）

```cpp
/* external/v4l2_codec2/v4l2/V4L2Encoder.cpp */
// 第 244 行：必须同时具备 M2M_MPLANE 与 STREAMING
// 第 254 行：输入/输出队列
mInputQueue  = mDevice->getQueue(V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
mOutputQueue = mDevice->getQueue(V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
// 第 158 行：BITRATE 失败即初始化失败
// 第 192 行：VIDIOC_S_PARM（timeperframe）失败即初始化失败
// 第 1016/1033 行：两个队列都按 V4L2_MEMORY_DMABUF 分配
// 第 318 行：FORCE_KEY_FRAME
// 第 248 行：要求 V4L2_ENC_CMD_STOP
/* V4L2Device.cpp:1277：编码器优先 NV12M，其次 NV12 */
```

全程没有 `MEDIA_REQUEST_IOC_*`，与本变更的驱动完全匹配。驱动侧必须实现的能力可以归纳为：`M2M_MPLANE + STREAMING`、NV12/NV12M 输入、H.264 输出、`BITRATE`、`S_PARM`、`ENC_CMD_STOP` 与 DMABUF 内存。

### 7.2 服务形态（A）

- 现有服务是 HIDL 1.2：`external/v4l2_codec2/service/Android.bp` 定义 `android.hardware.media.c2@1.2-service-v4l2`；
- 产品固定 `media.c2.hal.selection=aidl`（`frameworks/av/media/codec2/hal/common/HalSelection.cpp:57`），HIDL 实例不会被枚举；
- AOSP 的 AIDL 模板明确要求厂商替换 `StoreImpl`（`frameworks/av/media/codec2/hal/services/vendor.cpp:56`，`createComponent` 返回 `C2_NOT_FOUND`）。

因此本变更需要补的是 **AIDL store**，而不是重写编码组件。

### 7.3 Rockchip 的 Codec2 组件（B）

存在多个公开仓库（TinkerBoard、Khadas、Lineage-Rockchip），组件名为 `c2.rk.avc.encoder` / `c2.rk.hevc.encoder`，但：

- 形态是 HIDL 1.1；
- 仓库没有 LICENSE 文件，GitHub API 返回 `license: null`；
- 依赖 `libmpp`。

本变更不采用，避免引入无许可证代码与私有栈。

## 8. 路线对比

| 路线 | 内核 | 用户态 | 工作量 | 结论 |
| --- | --- | --- | --- | --- |
| VEPU121 + Bootlin | 移植 2021 年 staging 代码，改 stateless | 自写 C2 | 47–71 人日，且可能失败 | 不采用 |
| **RKVENC + V4L2** | 回移 2026-10 驱动 | 复用 `v4l2_codec2` + AIDL store | **20–35 人日**（内核 14–28 + C2 5–8） | **采用** |
| MPP | 移植私有驱动 | `libmpp` + 自写 C2 | 39–68 人日（不含 AIDL；含 AIDL 为 44–76） | 回退方案 |

> 工作量口径：RKVENC 的内核部分 14–28 人日来自上游作者的路线估计，C2 部分 5–8 人日为本次按 AIDL store 改造推算，二者相加得到 20–35。MPP 的数字来自另一路调研，未含许可证与安全审计成本。

## 9. 未决问题

已关闭：

1. RK3566 与 RK3568 的 RKVENC 寄存器一致性：H.264 的 I/P 帧与色度路径均已实测正常。
2. 双 bank IOMMU（`0xfdf40f00` + `0xfdf40f40`）与主线 `rockchip,rk3568-iommu` 的匹配：长时间编码会话稳定，无 IOMMU 报错。
3. P 帧参考链与 CBR：长时间投屏稳定，IDR 周期正常。

仍未验证：

4. 1080p 的 stride/对齐（实际按 1088 计）在 C2 层的传递：当前只在 1024x768 与 800x600 上验证。
5. HEVC 编码：驱动与硬件具备，`v4l2_codec2` 上游没有 HEVC encoder 实现。

## 10. 引用清单

### A 类：本次直接核实

| 主题 | 位置 |
| --- | --- |
| Hantro variant 仅 JPEG | `kernel-6.18/common/drivers/media/platform/verisilicon/rockchip_vpu_hw.c:761` |
| codec 位定义 | `kernel-6.18/common/drivers/media/platform/verisilicon/hantro.h:34` |
| 编码格式表 | `kernel-6.18/common/drivers/media/platform/verisilicon/rockchip_vpu_hw.c:27` |
| VEPU121 节点 | `kernel-6.18/common/arch/arm64/boot/dts/rockchip/rk356x-base.dtsi:599` |
| RKVENC 电源域 | `kernel-6.18/common/include/dt-bindings/power/rk3568-power.h:28` |
| RKVENC 时钟门控 | `kernel-6.18/common/drivers/clk/rockchip/clk-rk3568.c:1145` |
| Rockchip 平台驱动目录 | `kernel-6.18/common/drivers/media/platform/rockchip/` |
| 板级 fragment | `kernel-6.18/common/arch/arm64/configs/orangepi3b_gki.fragment` |
| 模块清单 | `kernel-6.18/common/BUILD.bazel` 的 `_ORANGEPI3B_MODULE_OUTS` |
| v4l2_codec2 队列与控件 | `external/v4l2_codec2/v4l2/V4L2Encoder.cpp:158,192,244,248,254,318,1016,1033` |
| 编码输入格式 | `external/v4l2_codec2/v4l2/V4L2Device.cpp:1277` |
| HIDL 服务模块 | `external/v4l2_codec2/service/Android.bp:39` |
| HAL 选择属性 | `frameworks/av/media/codec2/hal/common/HalSelection.cpp:57` |
| AIDL store 模板 | `frameworks/av/media/codec2/hal/services/vendor.cpp:56` |
| OpenWrt 补丁 183-01..08 | `git.openwrt.org/openwrt/openwrt` → `target/linux/rockchip/patches-6.18` |
| MPP 仓库状态与 LICENSES | `api.github.com/repos/rockchip-linux/mpp`、`.../contents/LICENSES` |

### B/C 类：外部来源

| 主题 | 链接 | 级别 |
| --- | --- | --- |
| Bootlin H.264 分支 | `github.com/bootlin/linux/tree/hantro/h264-encoding-v5.11` | B |
| Bootlin 用户态 demo | `github.com/bootlin/v4l2-hantro-h264-encoder` | B |
| RK3568 VEPU121 失败报告 | `lists.infradead.org/pipermail/linux-arm-kernel/2022-June/753489.html` | B |
| 测试者更正 | `lists.infradead.org/pipermail/linux-rockchip/2022-August/033672.html` | B |
| RKVENC v1 系列 | `lore.kernel.org/all/cover.1794666330.git.daniel@makrotopia.org/` | B |
| RK3576 VEPU510 RFC | `lwn.net/Articles/1084186/` | B |
| stateless encode v1 | `lore.kernel.org/all/20260522101653.2565125-1-paulk@sys-base.io/` | B |
| MPP DMCA 通知 | `github.com/github/dmca/blob/master/2025/12/2025-12-18-ffmpeg.md` | C |
| MPP 事件复盘 | `haksungjang.github.io/en/blog/2026/02/20/rockchip-and-ffmpeg-a-license-dispute-case-study/` | C |
| RK3566 V4L2 可行性报告 | `github.com/dgavriloff/rk3566-v4l2-feasibility` | C |
| MPP 6.18 移植先例与安全审计 | `github.com/yisding/rock-5b-ysp` | B |

> 注：`lore.kernel.org` 与部分邮件列表站点启用了反爬验证，本次未能直接抓取正文；相关结论来自转述，使用前建议在浏览器中打开原文复核。
