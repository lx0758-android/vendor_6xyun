# RKVENC v1 补丁序列（固定副本）

本目录保存 Orange Pi 3B（RK3566）硬件 H.264 编码所需的 RKVENC v1 补丁，
随 `vendor/6xyun/source` 仓库一起管理，供板级内核复现与后续升级时比对。

文件名统一为 `<序号>-<组件>-<动作>.patch`，与 `vendor/6xyun/source/patches/README.md`
的约定一致；`0001~0004` 的上游原始编号与 SHA256 见下表。

补丁本身不参与 Android 构建，由维护者在内核仓库执行 `git am`（`0001~0004`）；
`0005~0007` 是本地增量，仅作对照与向上游回移的参考。

## 来源

- 上游维护库：OpenWrt `openwrt/openwrt`
- 路径：`target/linux/rockchip/patches-6.18/`
- 作者：Daniel Golle `<daniel@makrotopia.org>`
- 抓取日期：2026-11-20
- 对应变更：`openspec/changes/orangepi-3b-encode-bringup`

## 采用的补丁

| 文件 | 原始名 | 行数 | 提交 | author date | SHA256（前 16 位） |
| --- | --- | ---: | --- | --- | --- |
| `0001-rkvenc-v1-dt-bindings.patch` | `183-01` | 127 | `a18e130d6caf` | 2026-10-12 | `f7c2136de3665324` |
| `0002-rkvenc-v1-encoder-driver.patch` | `183-03` | 4500 | `8f270f912d74` | 2026-10-16 | `e2dc3646ee35f33f` |
| `0003-rkvenc-v1-operating-points.patch` | `183-05` | 31 | `3abba483e809` | 2026-10-16 | `db22b160102f6b02` |
| `0004-rkvenc-v1-frequency-scaling.patch` | `183-06` | 640 | `37c56aa3b70a` | 2026-10-16 | `fe2612f678e2751a` |

> 板级内核中，以上四个补丁已经合并为单个提交
> `media: rockchip: 添加 RKVENC v1 编码器驱动`。本目录保留四个原始文件，
> 是为了追溯各自的上游身份与 SHA256；复现板级历史时，应用后需压成一个提交。

完整 SHA256：

```text
f7c2136de36653245cae6d5d8ae658a50174695be391d2a399c694bdde15117f  183-01
e2dc3646ee35f33f073ee6bd4dbab3318544f98bae9c02d49321d28f872f1ead  183-03
db22b160102f6b024829ec1cc461616a9307174d8b24719f70afcc260d9d4850  183-05
fe2612f678e2751aed0badcd1014e16d6904910f2391752f875ea2d1dbc5d5d4  183-06
```

## 未采用的补丁

| 原始名 | 原因 |
| --- | --- |
| `183-02` | 为 RV1126 增加 `PD_VEPU` 时钟树；RK3566 的 RKVENC 时钟已在 `clk-rk3568.c` 中 |
| `183-04` | RV1126 设备树节点 |
| `183-07` | RV1126 的 operating-points 节点 |
| `183-08` | RV1126 将 RKVENC 绑定到 NPU；该补丁 `From` 为全零，是 OpenWrt 折叠提交，无独立上游身份 |

## 本地增量（非上游）

| 文件 | 原因 |
| --- | --- |
| `0005-rkvenc-crop-selection.patch` | 有状态 V4L2 编码客户端在 `S_FMT` 之后会用 `VIDIOC_S_SELECTION` 声明可见矩形，失败再退到 `VIDIOC_S_CROP`；驱动两者都没有时，编码器创建直接失败（`Failed to crop to specified visible rectangle`）。该补丁补上 `g_selection`/`s_selection`，只接受与协商编码尺寸一致的矩形 |
| `0006-rkvenc-slice-cross-lines.patch` | 驱动漏写 `reg023`（`0x05c`）的 `sli_crs_en`（bit31），MPP 在公共初始化里无条件置 1。该位为 0 时，H.264 色度 DC 预测在宏块行边界不按左/上邻居规则连续，色度逐行累积漂移并饱和到 255，表现为画面偏品红加乱码。补上后与 MPP 一致 |
| `0007-rkvenc-rgba-input.patch` | 声明 `V4L2_PIX_FMT_ABGR32` 并配置硬件 CSC，让 VEPU541 直接接受 RGBA_8888 输入。此前 Codec2 用 libyuv 在 CPU 上转 NV12，1024x768 下 HAL 线程占满一个核；改为零拷贝后 CPU 降到接近 0 |
| `0008-rkvenc-vepu540-me-ram.patch` | RK3566/RK3568 是 VEPU540：按图片宽度计算 CIME line-buffer 宽度、在 ME RAM 容量内推导 `rama_h`/`rama_max`，并在宽度 > 1920 时按 CTU 行强制切 slice。驱动此前只实现 VEPU541 公式且未写 `cme_linebuf_w`，4K HEVC 只编码顶部若干 CTU 行 |
| `0009-rkvenc-afbc-input.patch` | VEPU540 支持 AFBC 视频源输入：新增 `YU08`（V2，解码器）与 `YV08`（V1，ISP/相机）单平面格式、header stride、`SRC_PROC.afbcd_en`（bit30）与 `DTRNS_MAP.afbc_bsize`；V2 的 `ADR_SRC1` 传 header 基址，V1 传 header+payload 偏移。V2 1080p HEVC 8bit 已上机验证；V1 待相机/ISP 验证。只支持 8bit 420，4:2:2 需补 SPS |

`JOINED_WITH_1ST_FRAME` 下「参数集放到硬件完成之后拼接」的修复已合入板级内核的适配提交，不再作为独立补丁；它解决的是编码会话被拆的问题，与颜色无关。

本地增量仅追加在固定补丁序列之上，不修改上游补丁内容；升级时先重置到原始序列，再重新评估本增量是否仍需要。

### 已回退的本地增量

以下三个补丁曾用于定位「画面整体偏品红」，多轮实验未闭环，已统一回退，避免在错误的假设上继续叠加改动：

旧编号与新编号会出现重复，下表按回退时的文件名记录：

| 原文件（已删除） | 回退原因 |
| --- | --- |
| `local-02-rkvenc-honor-input-stride.patch`（旧编号） | 改为沿用客户端 `bytesperline`。实测本机 gralloc 的跨度与 `ALIGN(width, 16)` 相同（1024），该改动不改变实际行为，只增加变量 |
| `local-03-rkvenc-set-chroma-src2.patch`（旧编号） | NV12 下把 `ADR_SRC2` 指向色度地址。与 MPP 一致，但不影响色度取址 |
| `local-04-rkvenc-bringup-src-params.patch`（旧编号） | `bringup_cfmt` / `bringup_strd1` 运行时扫描参数，属临时诊断代码 |

## 应用顺序

上游部分：

```bash
git -C kernel-6.18/common am \
  vendor/6xyun/source/patches/kernel/rkvenc-v1/upstream/0001-*.patch \
  vendor/6xyun/source/patches/kernel/rkvenc-v1/upstream/0002-*.patch \
  vendor/6xyun/source/patches/kernel/rkvenc-v1/upstream/0003-*.patch \
  vendor/6xyun/source/patches/kernel/rkvenc-v1/upstream/0004-*.patch
```

这四个补丁在板级内核里合并为**一个**提交，应用后需要 `git reset --soft`
回到基线再统一提交。

板级适配部分**不再逐个 `git am`**：它对应板级内核的
`feat: 完成 OrangePI-3B H.264 硬件编码适配` 提交，包含设备树、KMI、
`selection`、参数集后置、`sli_crs` 与 RGBA 输入。`0005/0006/0007` 保留在
这里只是为了对照和向上游回移，不能直接叠加在适配提交之上。

## 当前内核历史状态（2026-11-22）

板级内核目前只有两个提交：

1. `media: rockchip: 添加 RKVENC v1 编码器驱动`（`0001~0004` 合并）
2. `feat: 完成 OrangePI-3B H.264 硬件编码适配`——设备树、KMI、selection、
   参数集后置、`sli_crs`、RGBA 输入全部合入这一个提交

工作区为干净状态。补丁目录中的 `0005/0006/0007` 对应第 2 个提交里的三块
增量，保留它们是为了对照与向上游回移，不再单独成提交。

补丁按 6.18 编写；若板级内核版本变化导致冲突，以本目录的补丁为准手工合入，不要从 `develop` 分支重新抓取。
